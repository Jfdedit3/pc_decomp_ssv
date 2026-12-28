"""Pack the programs collected with userdata/program-dump for android/host/d3d9_progpack.inc.

    python tools/build_program_pack.py DUMP_DIR [DUMP_DIR ...] [--predicted DIR] [--keep OLD.bin] [--output android/host/program_pack.bin]

A dump folder holds one text file per program (d3d9_progpack.inc, program_dump). Order of the records = order of building
on a new installation: programs of more folders (tracks) first, then by first use. --keep adds the records of an older pack.

--predicted: programs in the same format that no run has drawn with yet, made on the PC from the shader pairs of the game
data. Record group 0: seen in a run; 1: predicted, the only variant of its shader pair; 2: one of several variants."""
import argparse
import collections
import re
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RECORD = struct.Struct('<QQIIIIIiI16s16sI')
HEAD = re.compile(rb'SSPROG1\norder (\d+)\nframe (\d+)\nvs ([0-9a-f]+)\nps ([0-9a-f]+)\nmask ([0-9a-f]+)\nalpha (-?\d+)\nsrgb ([0-9a-f]+)\nattr (\d+)\n')


def packable(record):
    # The render thread dumps the exact request separately. Bit 22 is its runtime-only flat retry.
    return not (record['srgb'] & (1 << 22))


def read_dump(path):
    data = path.read_bytes()
    m = HEAD.match(data)
    if not m:
        raise SystemExit(f'not a program dump: {path}')
    order, frame, count = int(m[1]), int(m[2]), int(m[8])
    at, usage, index, names = m.end(), [], [], []
    for _ in range(count):
        end = data.index(b'\n', at)
        u, i, name = data[at:end].split(b' ')
        usage.append(int(u)); index.append(int(i)); names.append(name)
        at = end + 1
    while data.startswith(b'sampler ', at):
        at = data.index(b'\n', at) + 1
    end = data.index(b'\n', at)
    word, a, b = data[at:end].split(b' ')
    vs, ps = data[end + 1:end + 1 + int(a)], data[end + 1 + int(a):]
    if word != b'text' or len(ps) != int(b) or b'\0' in vs + ps:
        raise SystemExit(f'cut program dump: {path}')
    if names and names[0] == b'-':
        names = []                                    # generated vertex half: fixed locations
    return order, frame, dict(vs_key=int(m[3], 16), ps_key=int(m[4], 16), mask=int(m[5], 16), alpha=int(m[6]), srgb=int(m[7], 16),
                              usage=bytes(usage).ljust(16, b'\0'), index=bytes(index).ljust(16, b'\0'), count=count,
                              names=b''.join(n + b'\n' for n in names), vs=vs, ps=ps)


def read_pack(path):
    data = path.read_bytes()
    magic, version, texts, count, raw, blob = struct.unpack_from('<4s5I', data)
    if magic != b'SSPP' or version != 1:
        raise SystemExit(f'not a program pack: {path}')
    data = zlib.decompress(data[24:]) if count else b''
    at = struct.unpack_from(f'<{texts}I', data, count * RECORD.size)
    base = count * RECORD.size + 4 * texts
    text = [data[base + a:data.index(b'\0', base + a)] for a in at]
    for i in range(count):
        v, p, vt, pt, nt, mask, srgb, alpha, n, usage, index, group = RECORD.unpack_from(data, i * RECORD.size)
        yield dict(vs_key=v, ps_key=p, mask=mask, alpha=alpha, srgb=srgb, usage=usage, index=index, count=n, names=text[nt], vs=text[vt], ps=text[pt], group=group)


def write_pack(records, out):
    texts, where = [], {}
    def text(t):
        if t not in where:
            where[t] = len(texts); texts.append(t)
        return where[t]
    body = b''.join(RECORD.pack(r['vs_key'], r['ps_key'], text(r['vs']), text(r['ps']), text(r['names']), r['mask'], r['srgb'], r['alpha'],
                                r['count'], r['usage'], r['index'], r['group']) for r in records)
    at, blob = [], b''.join(t + b'\0' for t in texts)
    n = 0
    for t in texts:
        at.append(n); n += len(t) + 1
    blob += b'\0' * (-len(blob) % 8)
    raw = body + struct.pack(f'<{len(at)}I', *at) + blob
    out.write_bytes(struct.pack('<4s5I', b'SSPP', 1, len(texts), len(records), len(raw), len(blob)) + zlib.compress(raw, 9))
    print(f'{len(records)} programs, {len(texts)} texts, {len(raw)} bytes, packed {out.stat().st_size}')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('dumps', type=Path, nargs='*')
    parser.add_argument('--predicted', type=Path, nargs='*', default=[])
    parser.add_argument('--keep', type=Path)
    parser.add_argument('--output', type=Path, default=ROOT / 'android/host/program_pack.bin')
    a = parser.parse_args()
    found = {}
    key = lambda r: (r['vs'], r['ps'], r['usage'], r['index'], r['count'], r['srgb'], r['vs_key'], r['ps_key'], r['mask'], r['alpha'])
    for d in a.dumps:
        for f in sorted(d.glob('*.txt')):
            order, frame, r = read_dump(f)
            if not packable(r):
                continue
            seen = found.setdefault(key(r), [0, frame, order, r])
            seen[0] += 1; seen[1:3] = min(seen[1:3], [frame, order])
    records = [r for n, frame, order, r in sorted(found.values(), key=lambda s: (-s[0], s[1], s[2]))]
    for r in records:
        r['group'] = 0
    guess = {}
    for d in a.predicted:
        for f in sorted(d.glob('*.txt')):
            r = read_dump(f)[2]
            if packable(r) and key(r) not in found:
                guess[key(r)] = r
    variants = collections.Counter((r['vs_key'], r['ps_key']) for r in [*records, *guess.values()])
    for r in guess.values():
        r['group'] = 1 if variants[r['vs_key'], r['ps_key']] == 1 else 2
    records += sorted(guess.values(), key=lambda r: (r['group'], r['vs_key'], r['ps_key'], r['srgb']))
    print('groups', dict(collections.Counter(r['group'] for r in records)))
    if a.keep:
        records += [r for r in read_pack(a.keep) if packable(r) and key(r) not in found and key(r) not in guess]
    write_pack(records, a.output)


if __name__ == '__main__':
    main()
