"""Read-only SM2/3 token scan of a full game copy (including embedded blobs).

ARK payloads are stored verbatim (see ark.py); CXF contains size-prefixed
bytecode, so a token scan also covers raw shaders outside CXF containers.
This cannot enumerate runtime HLSL specialization; use shader-dump for that.
"""
import argparse
import json
import mmap
import re
import struct
import zlib
from pathlib import Path
from build_shaderlib import fnv
from build_vk_boot_shaders import without_debug

HEADER = re.compile(b'[\x00\x01][\x02\x03][\xfe\xff]\xff')


def extract(data):
    for match in HEADER.finditer(data):
        start = match.start()
        pos = start + 4
        limit = min(len(data), start + 65536)
        instructions = 0
        while pos + 4 <= limit:
            token = struct.unpack_from('<I', data, pos)[0]
            if token == 0xffff:
                if instructions:
                    yield start, without_debug(data[start:pos + 4])
                break
            op = token & 0xffff
            if token & 0x80000000 or (op > 96 and op != 0xfffe):
                break
            count = 1 + ((token >> 16) & 0x7fff) if op == 0xfffe else 1 + ((token >> 24) & 15)
            if pos + count * 4 > limit:
                break
            if op != 0xfffe:
                instructions += 1
            pos += count * 4


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('game_root', type=Path)
    p.add_argument('--output', type=Path, default=Path('build/full-game-shaders'))
    p.add_argument('--inflate-zlib', action='store_true', help='Also inspect bounded embedded zlib streams (32 MiB output / 1 MiB input per candidate)')
    a = p.parse_args()
    a.output.mkdir(parents=True, exist_ok=True)
    records = {}
    files = 0
    for path in sorted(a.game_root.rglob('*')):
        if not path.is_file() or not path.stat().st_size:
            continue
        files += 1
        with path.open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
            def candidates():
                yield from extract(data)
                if a.inflate_zlib:
                    for m in re.finditer(b'\x78[\x01\x9c\xda]', data):
                        try:
                            decoded = zlib.decompressobj().decompress(data[m.start():m.start() + 1048576], 33554432)
                        except zlib.error:
                            continue
                        for offset, code in extract(decoded):
                            yield f'zlib@{m.start()}+{offset}', code
            for offset, code in candidates():
                key = f'{fnv(code):016x}'
                if key in records:
                    continue
                (a.output / (key + '.bin')).write_bytes(code)
                records[key] = dict(file=path.relative_to(a.game_root).as_posix(), offset=offset,
                                    bytes=len(code), stage='ps' if code[2] == 255 else 'vs')
    receipt = dict(files=files, vs=sum(r['stage'] == 'vs' for r in records.values()),
                   ps=sum(r['stage'] == 'ps' for r in records.values()), shaders=records)
    (a.output / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps({k: v for k, v in receipt.items() if k != 'shaders'}), flush=True)
    for key in ('9dd4169ec36fae7b', 'f6b1943e49faeba9'):
        print(key, records.get(key, 'NOT FOUND'), flush=True)


if __name__ == '__main__':
    main()
