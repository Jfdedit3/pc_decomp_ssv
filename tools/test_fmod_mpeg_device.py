"""Check the native FMOD MPEG/EQ kernels against the lifted decoder on an ARM64 device.

Compiles the lifted fmodex module and the DSP host file with the production flags, cuts MPEG
frames out of the game's own sound banks (read only) and decodes them twice on the device:
lifted bodies and native kernels. PCM and decoder state have to be identical. Nothing is
installed; the files live in /data/local/tmp/ssmpeg and are removed at the end.

  python -X utf8 tools/test_fmod_mpeg_device.py --serial SERIAL --game DIR [--bench]
"""
import argparse, collections, mmap, os, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from build_android import CLANG, generated_flags

OUT = ROOT / 'build/fmod-mpeg-test'
REMOTE = '/data/local/tmp/ssmpeg'
# slot 1, hybrid 2, antialias 4, EQ 32, layer II 64, dequantize 128 (8 = the older window-only kernel)
ALL = 1 | 2 | 4 | 32 | 64 | 128
BR = {(1,1):[0,32,64,96,128,160,192,224,256,288,320,352,384,416,448], (1,2):[0,32,48,56,64,80,96,112,128,160,192,224,256,320,384],
      (1,3):[0,32,40,48,56,64,80,96,112,128,160,192,224,256,320], (2,2):[0,8,16,24,32,40,48,56,64,80,96,112,128,144,160]}
SR = {3:[44100,48000,32000], 2:[22050,24000,16000], 0:[11025,12000,8000]}

def hdr(b, i):
    h, = struct.unpack_from('>I', b, i)
    if h >> 21 != 0x7ff: return None
    v = h >> 19 & 3; layer = 4 - (h >> 17 & 3); bi = h >> 12 & 15; si = h >> 10 & 3
    if v == 1 or layer not in (2, 3) or bi in (0, 15) or si == 3: return None
    br = BR[(1, layer) if v == 3 else (2, 2)][bi]; sr = SR[v][si]; pad = h >> 9 & 1
    n = (144 if v == 3 or layer == 2 else 72) * br * 1000 // sr + pad
    return layer, 1 if (h >> 6 & 3) == 3 else 2, sr, n, h & 0xfffe0c00


def frames(b, limit):
    r = []; i = 0; first = None
    while i + 4 <= len(b) and len(r) < limit:
        for skip in range(0, 17):
            if i + skip + 4 > len(b): break
            x = hdr(b, i + skip)
            if x and (first is None or x[4] == first[4]) and i + skip + x[3] <= len(b) and not any(b[i:i+skip]): break
        else: break
        if not x or i + skip + 4 > len(b): break
        i += skip
        if first is None: first = x
        r.append(bytes(b[i:i + x[3]])); i += x[3]
    return first, r


def extract(game, target):
    files = [str(game / 'data') + '/' + p for p in ('audio/release/music/music.fsb', 'audio/release/global/global_streamed.fsb', 'audio/release/locales/downtown/downtown_streamed.fsb', 'audio/release/menu/frontendmenu.fsb', 'resident.ark')]
    streams = []
    for p in files:
        with open(p, 'rb') as f:
            m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
            i = m.find(b'FSB'); quota = {2: 4, 3: 28}; have = collections.Counter()
            while i >= 0:
                if m[i:i+4] in (b'FSB4', b'FSB3'):
                    n, sh, data, ver, fl = struct.unpack_from('<iiiII', m, i + 4)
                    base = 0x18 if m[i+3:i+4] == b'3' else 0x30
                    if 0 < n < 2000 and 0 < sh < 1 << 20 and 0x30000 <= ver < 0x50000:
                        off = i + base; dp = off + sh
                        for k in range(n):
                            size, = struct.unpack_from('<H', m, off); nm = m[off+2:off+32].split(b'\0')[0]
                            lng, cl, ls, le, mode, fr = struct.unpack_from('<IIIIIi', m, off + 32); ch, = struct.unpack_from('<H', m, off + 62)
                            if mode & 0x200:
                                b = m[dp:dp + min(cl, 1 << 21)]
                                first, fs = frames(b, 160)
                                if first:
                                    key = (first[0], first[1], first[2] > 30000)
                                    if len(fs) >= 12 and have[key] < quota[first[0]]:
                                        have[key] += 1; streams.append((nm, first, fs))
                            dp += cl; dp = (dp + 31) // 32 * 32 if fl & 0x40 else dp; off += size
                i = m.find(b'FSB', i + 4)
            m.close()
    with open(target, 'wb') as f:
        f.write(struct.pack('<I', len(streams)))
        for nm, x, fs in streams:
            f.write(struct.pack('<32sIIII', nm[:31], x[0], x[1], x[2], len(fs)))
            for b in fs: f.write(struct.pack('<I', len(b)) + b)
    print(len(streams), 'streams,', target.stat().st_size, 'bytes')


def build():
    generated = ROOT / 'generated'
    common = ['--target=aarch64-linux-android26', '-O2', '-fno-strict-aliasing', '-fwrapv', '-fvisibility=hidden', '-fPIC',
              '-ffp-contract=off', '-fno-math-errno', '-g0', '-DRECOMP_X87_WINDOW', '-Iandroid/runtime', '-Iandroid/host']
    host = common + ['-std=gnu11', '-w', '-fno-fast-math']
    jobs = [(p, generated_flags(common, p, generated, True, [])) for p in sorted((generated / 'fmodex').glob('functions_*.c'))]
    # The test brings its own switch so that both paths live in one binary.
    jobs += [(ROOT / 'android/host/ss_fmod_native_dsp.c', host + ['-Dss_fmod_native_dsp_enabled=ss_real_enabled']),
             (ROOT / 'android/host/guest_mem.c', host), (ROOT / 'tools/tests/fmod_mpeg_device.c', host)]
    OUT.mkdir(parents=True, exist_ok=True)

    def compile_one(job):
        obj = OUT / (job[0].stem + '.o')
        subprocess.run([str(CLANG), *job[1], '-c', str(job[0]), '-o', str(obj)], cwd=ROOT, check=True)
        return obj
    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, jobs))
    subprocess.run([str(CLANG), '--target=aarch64-linux-android26', '-Wl,--unresolved-symbols=ignore-all', *map(str, objects),
                    '-o', str(OUT / 'mpegtest'), '-lm', '-llog'], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--serial', required=True)
    parser.add_argument('--game', type=Path, required=True, help='game folder with data/ (only read)')
    parser.add_argument('--bench', action='store_true', help='also print cycles a slot, lifted and native')
    args = parser.parse_args()
    build()
    extract(args.game, OUT / 'streams.bin')
    env = dict(os.environ, MSYS_NO_PATHCONV='1')

    def adb(*command, check=True):
        return subprocess.run(['adb', '-s', args.serial, *command], env=env, check=check, timeout=300, capture_output=True, text=True).stdout
    adb('shell', 'mkdir -p ' + REMOTE)
    failed = False
    try:
        for path in (OUT / 'mpegtest', OUT / 'streams.bin', ROOT / 'original/modules/fmodex.dll'):
            adb('push', str(path), REMOTE + '/' + path.name)
        commands = [f'verify {ALL}', 'eq 4000']
        if args.bench:
            commands += [f'bench 3 1 3 0 8 {ALL}', f'bench 2 2 3 0 8 {ALL}']
        for command in commands:
            text = adb('shell', f'cd {REMOTE} && chmod 755 mpegtest && ./mpegtest fmodex.dll streams.bin {command}; echo exit=$?', check=False)
            print(text.strip())
            failed |= 'exit=0' not in text
    finally:
        adb('shell', 'rm -rf ' + REMOTE, check=False)
    sys.exit('FAILED' if failed else 0)


if __name__ == '__main__':
    main()
