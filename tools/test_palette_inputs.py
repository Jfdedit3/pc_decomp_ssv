"""Verify the SM3 palette inputs against the generated table and optional game data."""
import argparse
from collections import Counter
from pathlib import Path
import re
import struct

from generate_palette_inputs import HOST, generate, shader_input


def check_pack(path, rows):
    """Check the actual GLSL declarations and blend arithmetic independently of SM3."""
    from build_program_pack import read_pack

    keys = set()
    for record in read_pack(path):
        source = record['vs'].decode()
        if 'texture2DLod(vs_s0,' not in source or 'vs_c40.x)' not in source:
            continue
        key = record['vs_key']
        keys.add(key)
        if key not in rows:
            raise SystemExit(f'uncatalogued matrix shader in program pack {key:016x}')
        register, tc, first, n = rows[key]
        attrs = dict(zip(record['names'].decode().splitlines(), zip(record['usage'], record['index'])))
        index, weight = f'vs_v{register}', f'vs_v{register-1}'
        first_address = f"({index}.{'xy'[first]} * vs_c40.x) + vs_c40.y;"
        if (attrs.get(index) != (5, tc) or first_address not in source
                or source.count('texture2DLod(vs_s0,') != (3 if n == 1 else 6)):
            raise SystemExit(f'wrong matrix index or row count in program pack {key:016x}')
        if n > 1 and (attrs.get(weight) != (5, tc-1) or source.count(f' * {weight}.xxxx') != 3):
            raise SystemExit(f'wrong matrix weight input in program pack {key:016x}')
        if n == 2 and (source.count(f' * {weight}.yyyy') != 3
                       or f'({index}.x * vs_c40.x) + vs_c40.y;' not in source):
            raise SystemExit(f'wrong two-way blend in program pack {key:016x}')
        if n >= 3 and (f'const ivec4 vs_i0 = ivec4({n-1},' not in source or 'rep1 < vs_i0.x' not in source
                       or any(f"{name}.{'yzw'[:n-1]}" not in source for name in (index, weight))):
            raise SystemExit(f'wrong matrix loop in program pack {key:016x}')
    if len(keys) < 94 or 0xc5c213240fc0e80f not in keys:
        raise SystemExit(f'incomplete matrix coverage in program pack ({len(keys)} shaders)')
    print(f'PASS: {len(keys)} matrix shader inputs match the GLSL program pack')


def check_rejections(folders):
    # Corrupt one real operand at a time in memory. A wrong semantic, repeated
    # weight, inconsistent REP count or non-identity selector must fail closed.
    mutations = {
        1: ((0x0200001f, 0x80000005, 0x900f0001), (0x0200001f, 0x80000003, 0x900f0001)),
        2: ((0x90550001,), (0x90000001,)),
        3: ((0x05000030, 0xf00f0000, 2), (0x05000030, 0xf00f0000, 3)),
        4: ((0x05000051, 0xa00f0000, 0x3f800000), (0x05000051, 0xa00f0000, 0)),
    }
    for folder in folders:
        for path in sorted(folder.glob('*.bin')):
            data = path.read_bytes()
            row = shader_input(data)
            if not row or row[1][3] not in mutations:
                continue
            n = row[1][3]
            old, new = (struct.pack(f'<{len(a)}I', *a) for a in mutations[n])
            if old not in data:
                continue
            try:
                shader_input(data.replace(old, new, 1))
            except ValueError:
                del mutations[n]
                if not mutations:
                    print('PASS: rejected invalid SM3 operands for 1, 2, 3 and 4 influences')
                    return
            else:
                raise SystemExit(f'accepted corrupted {n}-matrix input in {path}')
    raise SystemExit(f'missing SM3 fixtures for {list(mutations)} influences')


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('dumps', nargs='*', type=Path)
parser.add_argument('--powerplays', type=Path, help='verify against a complete game data directory')
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
folders = args.dumps or [root/'original/shaders', root/'build/full-game-shaders', root/'build/full-game-inflated-shaders']
if not any(next(folder.glob('*.bin'), None) for folder in folders):
    raise SystemExit('shader dumps not found in ' + ', '.join(map(str, folders)))

data = args.powerplays
if data is None and (root/'original/game-from-103/data/downtownpowerplays.ark').is_file():
    data = root/'original/game-from-103/data'
actual = (HOST/'d3d9_palette_inputs.inc').read_text()
try:
    expected = generate(folders, powerplays=data)
    if generate(folders, vk_boot=None) != expected:
        raise SystemExit('portable table differs from the verified matrix inputs')
except ValueError as error:
    raise SystemExit(str(error)) from error
if actual != expected:
    raise SystemExit('missing/stale palette shader input; run tools/generate_palette_inputs.py')
pairs = re.findall(r'UINT64_C\(0x([0-9a-f]{16})\), ([\d, ]+) }', actual)
rows = {int(key, 16): tuple(map(int, fields.split(', '))) for key, fields in pairs}
if (len(pairs) != 180 or list(rows) != sorted(rows)
        or Counter(row[3] for row in rows.values()) != {1: 79, 2: 44, 3: 25, 4: 32}):
    raise SystemExit('expected 180 sorted matrix inputs with 1 to 4 influences')
for key, layout in {
    0x589a931c98035b6b: (1, 0, 0, 1), 0x944a4b7b707c405e: (1, 0, 0, 1),
    0x77cf89cc512c4c99: (2, 1, 1, 2), 0x884f3ec19d3fc11d: (2, 1, 0, 3),
    0x89cd5f1d131fefa5: (2, 2, 0, 4), 0x5bad36a00b5f2dc2: (3, 2, 0, 4),
    0x009d2f27c327abe9: (1, 0, 0, 1), 0xc5c213240fc0e80f: (1, 0, 0, 1),
}.items():
    if rows.get(key) != layout:
        raise SystemExit(f'wrong matrix input {key:016x}')
print('PASS: 180 matrix shader inputs match the portable table')
if (HOST/'cdr_vk_boot.inc').is_file():
    print('PASS: verified all 116 boot matrix shaders')
if data is not None:
    print('PASS: verified all 180 matrix shaders from PowerPlay archives')
if (HOST/'program_pack.bin').is_file():
    check_pack(HOST/'program_pack.bin', rows)
check_rejections(folders)
deform = (HOST/'d3d9_deform_inputs.inc').read_text()
if deform != generate(folders, deform=True) or deform.count('UINT64_C(') != 69:
    raise SystemExit('missing/stale point input table; run tools/generate_palette_inputs.py --deform')
print('PASS: all 69 deformation shaders match the control point input table')
