"""Make android/host/program_pack.bin again from the game data (after a change of the shader texts, or with new dumps).

    python tools/program_pack/generate.py GAME_DIR --work WORK_DIR [--dumps DIR ...] [--output FILE]

GAME_DIR is only read. The programs seen in races come from the present pack (group 0) and from --dumps (folders written
by the port with userdata/program-dump). The others are predicted: every vertex/pixel shader pair of the game's CXF
containers, also in the LZSS packed power play archives, times the sRGB keys its samplers can have. A key bit is the
sampler's SRGBTEXTURE state; the programs seen tell which states a sampler name comes with.
packgen.c makes the final texts with the host's own functions (Windows, Visual Studio build tools)."""
import argparse
import collections
from concurrent.futures import ProcessPoolExecutor
import itertools
import mmap
from pathlib import Path
import re
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from build_program_pack import packable, read_dump, read_pack, write_pack
from extract_shader_corpus import fnv, without_debug
from sm3_census import iter_cxf_blobs

VCVARS = 'C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Auxiliary/Build/vcvars64.bat'

PORT_KEYS = (127 << 24) | (1 << 20) | (1 << 21) | (1 << 23)  # picture and lighting variants


def unpack_lzss(data, at, size):
    """Okumura LZSS, 4 KB window written from 0xFEE on; stops at the end of the data."""
    out, flags, data = bytearray(4096), 0, data + bytes(2)
    while len(out) < 4096 + size and at + 2 < len(data):
        flags >>= 1
        if not flags & 0x100:
            flags = data[at] | 0xFF00
            at += 1
        if flags & 1:
            out.append(data[at])
            at += 1
        else:
            pair = data[at] | data[at + 1] << 8
            at += 2
            back = (len(out) - 4096 + 0xFEE - (pair & 0xFF | pair >> 12 << 8)) & 0xFFF or 4096
            for _ in range((pair >> 8 & 15) + 3):
                out.append(out[-back])
    return bytes(out[4096:4096 + size])


def containers(path):
    with open(path, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
        packed = path.name.lower().endswith('powerplays.ark')
        at = data.find(b'CXF\0')
        while at >= 0:
            if not packed:
                yield data[at:at + (8 << 20)]
            elif at >= 13 and data[at - 1] & 15 == 15:       # four literals after the 12 byte header: the magic
                size = struct.unpack_from('<I', data, at - 5)[0]
                if 16 < size < 64 << 20:
                    yield unpack_lzss(data[at - 1:at - 1 + 2 * size], 0, size)
            at = data.find(b'CXF\0', at + 4)


def shader_pairs(path):
    pairs, code = collections.defaultdict(set), {}
    for chunk in containers(path):
        blobs = []
        try:
            for blob in iter_cxf_blobs(chunk):
                blobs.append(blob)
        except (ValueError, struct.error, UnicodeDecodeError):
            pass                                             # the magic by chance, or a cut container: what was read counts
        for (name, vs), (other, ps) in zip(blobs[::2], blobs[1::2]):
            if name != other or not vs or not ps:
                continue
            key = fnv(without_debug(vs)), fnv(without_debug(ps))
            code['vs', key[0]], code['ps', key[1]] = vs, ps
            pairs[key].add(str(name).split('x')[0])
    return dict(pairs), code


def samplers(code):
    """[(name without the effect's number, register)] of the constant table."""
    at = code.find(b'CTAB')
    if at < 0:
        return []
    base = at + 4
    count, info = struct.unpack_from('<II', code, base + 12)
    out = []
    for k in range(count):
        name, kind, register = struct.unpack_from('<IHH', code, base + info + 20 * k)
        if kind == 3:
            text = code[base + name:code.index(b'\0', base + name)].decode('latin1')
            out.append((re.sub(r'_\d+(?=_)', '', text), register))
    return out


def predict(pairs, code, seen):
    names, words = collections.defaultdict(collections.Counter), collections.defaultdict(dict)
    for r in seen:
        if ('ps', r['ps_key']) in code:
            for name, register in samplers(code['ps', r['ps_key']]):
                names[name][r['srgb'] >> register & 1] += 1
    for name, states in names.items():
        words[name.split('_')[-1]][name] = states

    def states(name):
        """The states seen with this name; of a name seen less than ten times also those of its last word, if three effects have it."""
        found, alike = names.get(name, collections.Counter()), words.get(name.split('_')[-1], {})
        lists = [found] if sum(found.values()) >= 10 else [found, sum(alike.values(), collections.Counter())] if len(alike) > 2 else []
        both = {s for c in lists for s in (0, 1) if c[s] and c[s] >= .05 * sum(c.values())}
        return sorted(both | {s for s in (0, 1) if found[s]}) or [0, 1]

    for (vs, ps), kinds in pairs.items():
        if kinds == {'2'}:
            continue                                         # combinations 2x...: no run has drawn with one
        bits = [[s << register for s in states(name)] for name, register in samplers(code['ps', ps])]
        for choice in itertools.product(*bits):
            yield vs, ps, 0, 0, sum(choice)


def build_packgen(work, host):
    def cut(name, function):
        text = (host / name).read_text(encoding='utf-8')
        m = re.search(r'^(static )?[^\n;]*\b' + function + r'\([^;{]*\)\n\{', text, re.M)
        if not m:
            raise SystemExit(f'{function} is not in {name}: update generate.py')
        return text[m.start():text.index('\n}\n', m.start()) + 3] + '\n'
    (work / 'texts.inc').write_text(''.join(cut(*x) for x in (
        ('cdr_shader_create.inc', 'shader_normal_key'), ('cdr_shader_create.inc', 'with_synthetic_ctab'),
        ('d3d9_srgb.inc', 'd3d_gl_srgb_source'), ('d3d9_shader.c', 'vertex_source'),
        ('d3d9_shader.c', 'reconcile_varyings'), ('d3d9_shader.c', 'program_texts'))), encoding='utf-8', newline='\n')
    (work / 'pthread.h').write_text("""/* one thread */
typedef int pthread_mutex_t;
#define PTHREAD_MUTEX_INITIALIZER 0
#define pthread_mutex_lock(m) ((void)(m))
#define pthread_mutex_unlock(m) ((void)(m))
""")
    mojo = ROOT / 'build/third_party/mojoshader'
    parts = ['mojoshader', 'mojoshader_common', 'mojoshader_assembler', 'mojoshader_preprocessor', 'mojoshader_lexer', 'mojoshader_effects',
             *('profiles/mojoshader_profile_' + p for p in ('common', 'glsl', 'd3d', 'bytecode'))]
    off = ['/DSUPPORT_PROFILE_' + p + '=0' for p in ('HLSL', 'ARB1', 'ARB1_NV', 'METAL', 'SPIRV', 'GLSPIRV', 'GLSL120')]
    # This PC tool reads GLSL only. Omit unused SPIR-V data from its private copy
    # to avoid >2 GB compiler memory; production shader data remains untouched.
    (work / 'cdr_shaderlib.c').write_text((host / 'cdr_shaderlib.c').read_text(encoding='utf-8'), encoding='utf-8')
    with (host / 'cdr_shader_library.inc').open(encoding='utf-8') as src, (work / 'cdr_shader_library.inc').open('w', encoding='utf-8') as dst:
        for line in src:
            if line.startswith('static const uint32_t spv_'):
                line = line[:line.index('{')] + '{0};\n'
            dst.write(line)
    command = ['cl', '/nologo', '/O2', '/w', '/utf-8', '/MP1', '/D_CRT_SECURE_NO_WARNINGS', '/DMOJOSHADER_EFFECT_SUPPORT',
               '/DMOJOSHADER_FLIP_RENDERTARGET', '/DMOJOSHADER_DEPTH_CLIPPING', *off, f'/I{work}', f'/I{host}', f'/I{mojo}',
               str(HERE / 'packgen.c'), str(host / 'cdr_shader_patch.c'), str(work / 'cdr_shaderlib.c'),
               *(str(mojo / (p + '.c')) for p in parts), '/link', f'/OUT:{work / "packgen.exe"}']
    (work / 'build.cmd').write_text(f'@echo off\ncall "{VCVARS}" >nul\n{subprocess.list2cmdline(command)}\n')
    built = subprocess.run(['cmd', '/c', str(work / 'build.cmd')], cwd=work, capture_output=True, text=True, errors='replace', timeout=240)
    if built.returncode:
        raise SystemExit((built.stdout + built.stderr)[-3000:])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('game', type=Path)
    parser.add_argument('--work', type=Path, required=True)
    parser.add_argument('--dumps', type=Path, nargs='*', default=[])
    parser.add_argument('--pack', type=Path, default=ROOT / 'android/host/program_pack.bin', help='the present pack')
    parser.add_argument('--output', type=Path, default=ROOT / 'android/host/program_pack.bin')
    parser.add_argument('--reuse-packgen', action='store_true', help='reuse a packgen already built from these exact sources')
    a = parser.parse_args()
    work = a.work.resolve()
    state = lambda r: (r['vs_key'], r['ps_key'], r['mask'], r['alpha'], r['srgb'])
    seen, port = {}, []
    if a.pack.is_file():
        seen = {state(r): r for r in read_pack(a.pack) if r['group'] == 0 and packable(r)}
    for r in (r for d in a.dumps for _, _, r in sorted((read_dump(f) for f in d.glob('*.txt')), key=lambda x: x[:2])):
        if not packable(r):
            continue
        if not r['srgb'] & PORT_KEYS:
            seen[state(r)] = r
        else:
            port.append(dict(r, srgb=r['srgb'] & ~PORT_KEYS))
    pairs, code = collections.defaultdict(set), {}
    files = sorted(p for p in a.game.rglob('*') if p.is_file() and p.stat().st_size > 1000)
    with ProcessPoolExecutor(2) as pool:
        for found, blobs in pool.map(shader_pairs, files):
            code.update(blobs)
            for key, kinds in found.items():
                pairs[key] |= kinds
    known = lambda s: ('vs', s[0]) in code and ('ps', s[1]) in code
    for r in port:                                           # the host lists these variants itself; the text is made anew
        if known(state(r)):
            seen.setdefault(state(r), r)
    wanted = [s for s in seen if known(s)]
    wanted += sorted(set(predict(pairs, code, seen.values())) - set(seen))
    base_wanted = list(wanted)
    for v, p, m, al, x in base_wanted:
        count = 8 if p == 0x4f145fe7b381179f else 2 if p == 0xbbd2f62f47c9b06e else 1
        for variant in range(1, count):
            flags = ((variant & 1) << 20) | ((variant & 2) << 20) | ((variant & 4) << 21)
            wanted.append((v, p, m, al, x | flags))
    wanted = list(dict.fromkeys(wanted))
    print(len(pairs), 'shader pairs in the game data;', len(seen), 'programs seen,', len(seen) - sum(map(known, seen)),
          'of them not from the game data (text kept as it is);', len(wanted), 'to generate')
    out = work / 'texts'
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob('*.txt'):
        old.unlink()
    for s in {x for w in wanted for x in (('vs', w[0]), ('ps', w[1]))}:
        (work / f'{s[0]}_{s[1]:016x}.bin').write_bytes(code[s])
    (work / 'list.txt').write_text(''.join(f'vs_{v:016x}.bin ps_{p:016x}.bin {m:x} {al} {x:x}\n' for v, p, m, al, x in wanted), newline='\n')
    if not a.reuse_packgen:
        build_packgen(work, ROOT / 'android/host')
    subprocess.run([str(work / 'packgen.exe'), 'list.txt', 'texts'], cwd=work, check=True)
    made = {state(r): r for r in (read_dump(f)[2] for f in out.glob('*.txt'))}
    print(len(set(wanted) - set(made)), 'could not be generated')
    changed = sum(k in made and any(made[k][x] != r[x] for x in ('vs', 'ps', 'names')) for k, r in seen.items())
    print(changed, 'of the programs seen have another text now')
    variants = collections.Counter(k[:2] for k in {**seen, **made})
    records = [dict(made.get(k, r), group=0) for k, r in seen.items()]
    guesses = [dict(made[k], group=1 if variants[k[:2]] == 1 else 2) for k in wanted if k in made and k not in seen]
    write_pack(records + sorted(guesses, key=lambda r: (r['group'], *state(r))), a.output)


if __name__ == '__main__':
    main()
