"""Generate/check palette inputs from the project's original D3D9 shader dumps."""
import argparse
from collections import Counter
from pathlib import Path
import re
import struct


HOST = Path(__file__).resolve().parents[1] / 'android/host'
# Extra normalized VS keys observed in cdr_vk_boot.inc beyond the 51 base
# dumps. Keep only the input metadata for hosts without this local include.
# Layout: index input register, TEXCOORD number, first index lane, influences.
# 589a931c98035b6b was also captured on Android in drawid-run3 and drawid-run4.
_BOOT_EXTRA = {
    (1, 0, 0, 1): (
        0x03520e4e1bab7bbe, 0x0860f06ea078d044, 0x0a13674f67069a4e, 0x4799685971077df1,
        0x5874f2b28c7fa1b4, 0x589a931c98035b6b, 0x649353ba7679657b, 0x6b01484bc65379ca,
        0x6d92a6fd8eff4128, 0x84160359bf2c28ca, 0x944a4b7b707c405e, 0x9bc48fed4461f6af,
        0x9f0fde6396d7c730, 0xa233e74da59efe75, 0xaa1b65f5debda6a1, 0xb3108b69429bf87e,
        0xbc65dee26d612ce8, 0xc08b7c72e3f4b430, 0xd42d88ae37dda540, 0xd5664c552cf83b5b,
        0xe3d14af9386aa4cb, 0xec7d646d9746aeb4, 0xecad4b847a8d9df3, 0xfd2e69ad87cbf2b3,
    ),
    (1, 1, 0, 1): (
        0xd2da66dbfacdd8cf,
    ),
    (2, 1, 0, 1): (
        0x164e6b88aa8d5ff8, 0x8a3c63d2f0750c57, 0x8dc021814883c33d, 0xef11aad91d13c6e2,
    ),
    (2, 1, 0, 3): (
        0x4b4fc07e8146a75d, 0x884f3ec19d3fc11d, 0x8deb2e3c9572ab21, 0xb10d8cf179af8637,
        0xb619a6fea461f15c, 0xd3c885b960a9e241, 0xd7810e79e2cc2b22,
    ),
    (2, 1, 0, 4): (
        0x1c365ed131599a73, 0x3b1125bf7731d135, 0x4b8b29ea3235df1b, 0x54faa668fc79953d,
        0x60135dfb5762fec9, 0x6bbd93da9fbcdf78, 0x6f82287f76a1734e, 0x78a0cf23e5f942d3,
        0x7b02c1b03e2e8eba, 0xaeaec27dc9ad556a,
    ),
    (2, 1, 1, 2): (
        0x3b27d8ced8923b39, 0x5652a25914d0d556, 0x59fab1e765c24dfd, 0x6f33925fc2e4d63c,
        0x77cf89cc512c4c99, 0x77fb6a5223c7ad4f, 0x7a075949a9c6a22e, 0x9db3214acda935dc,
        0xb2132b9a525b3a53, 0xb46cf4427f365091, 0xb5405463bfe1f524, 0xcae4e3ee9750061b,
        0xd99bb356dedfda72, 0xe65f24b8d9d63230, 0xf299177a75bd0959,
    ),
    (2, 2, 0, 4): (
        0x89cd5f1d131fefa5,
    ),
    (2, 2, 1, 2): (
        0xe4d25a7e8063c53a,
    ),
    (3, 2, 0, 4): (
        0x5bad36a00b5f2dc2,
    ),
    (3, 2, 1, 2): (
        0x5f5c5cea15a31613,
    ),
}
BOOT_EXTRA = {key: layout for layout, keys in _BOOT_EXTRA.items() for key in keys}
# Other SM3 layouts in the PowerPlay archives, including c5c213240fc0e80f
# from end_sequencepowerplays.ark (also used in two group-2 GLES programs).
_POWERPLAY_EXTRA = {
    (1, 0, 0, 1): (
        0x009d2f27c327abe9, 0x051fa8b66c32da2c, 0x09a3219e769ba07c, 0x1cb3e9c578d006d2,
        0x21ff03a50383a2d0, 0x38ad6f35c40a7dd7, 0x45531ef9d1a642a0, 0x5b39fbdded39c2fb,
        0x60d68a79188cea2e, 0x6a3172952d999c63, 0x742f1db7b3291540, 0x79ed6438eaba9535,
        0x7a94a843f778f601, 0x8ccbf99e6c416bae, 0x9ddd7e3588358919, 0xaa29c1f9c46297ee,
        0xaa809913a25cb600, 0xae8a09e8e7c5de90, 0xaf8df762ce080f12, 0xb182a667331b2ffb,
        0xc0c7c60e183518c3, 0xc5c213240fc0e80f, 0xc74aefc947b5ca4d, 0xdef9eafc7152338d,
        0xf34585e3dd61132e, 0xfd7b84393ee281b7,
    ),
    (2, 1, 0, 1): (
        0x47e17230112a0a58, 0x8577e44287171ee5, 0xa4922acfe0c4d451, 0xe2aa78a62439dbae,
    ),
    (2, 1, 0, 3): (
        0x0ed4fdf2cc5b77fb, 0x1932e05bd16e9792, 0x1e050827c1806def, 0x24ab9b230c981c2a,
        0x58c19bb3a338f870, 0x91d44cba1145b922, 0xc4c85ab61057b060,
    ),
    (2, 1, 0, 4): (
        0x2343ca2f098d5a34, 0x5a0073665b2fa64d, 0x698ea6531db8ca46, 0x83e607263fffa08f,
        0x9ea586bdba555252, 0xaf710dce15a2790e, 0xb5767c38f4d4ae71, 0xbf45b1cb66d2819c,
        0xd860b41bfe4a8282, 0xf2307941c190a519,
    ),
    (2, 1, 1, 2): (
        0x03cf3456c5432100, 0x12a69ce83a2bbc96, 0x247be7cec240c986, 0x251f5c87b00d8560,
        0x3a9d9a1764891ff8, 0x3fe164953dd24d41, 0x47ef021fe0b2b603, 0x6c2855298ffd4c26,
        0x7154d0c7b3edbf38, 0x7e3d16a74e23f019, 0xbaff118194b9a623, 0xdc44b903de7ba208,
        0xdeb555abc16e28d4, 0xf45fda7e7935e3e5, 0xfefbbf8a48894057,
    ),
    (3, 2, 0, 4): (
        0x679cb79d69c8adbb,
    ),
    (3, 2, 1, 2): (
        0x0ecc32896dd838d2,
    ),
}
POWERPLAY_EXTRA = {key: layout for layout, keys in _POWERPLAY_EXTRA.items() for key in keys}


def boot_shaders(path):
    """Read only the SM3 bytecode records, independent of the Vulkan backend."""
    with path.open(encoding='ascii') as source:
        for line in source:
            if line.startswith('static const uint8_t vk_boot_'):
                match = re.fullmatch(r'static const uint8_t vk_boot_\d+_bytes\[\] = \{([0-9,]+)\};', line.rstrip())
                if not match:
                    raise ValueError('unexpected boot bytecode record')
                data = bytes(map(int, match[1].split(',')))
                if data[2:4] == b'\xfe\xff':
                    yield data


def regtype(x):
    return ((x >> 28) & 7) | ((x >> 8) & 0x18)


def lane(x, k=0):
    return (x >> (16+2*k)) & 3


def matrix_input(ops, declarations):
    """Check matrix addresses, row weights and the optional REP over extra influences."""
    # The first address for each matrix is MAD id * c40.x + c40.y.
    # c40.z also addresses the motion ID and must not count as another bone.
    addresses = [a[1] for op, a in ops if op == 4 and regtype(a[2]) == 2 and a[2] & 2047 == 40
                 and lane(a[2]) == 0 and regtype(a[3]) == 2 and a[3] & 2047 == 40 and lane(a[3]) == 1]
    fetches = sum(op == 95 and regtype(a[-1]) == 10 and a[-1] & 2047 == 0 for op, a in ops)
    if not addresses or fetches != 3 * len(addresses) or regtype(addresses[0]) != 1:
        raise ValueError('expected three s0 row fetches per c40 matrix address')
    register = addresses[0] & 2047
    usage, index = declarations[register]
    first = lane(addresses[0])
    if usage != 5:
        raise ValueError('matrix indices must use TEXCOORD')
    repeat = [i for i, (op, _) in enumerate(ops) if op == 38]
    ends = [i for i, (op, _) in enumerate(ops) if op == 39]
    # One matrix has no weights. Two matrices are statically unrolled, y before x.
    if not repeat and not ends and len(addresses) == 1 and first == 0:
        return register, index, first, 1
    if len(addresses) != 2 or not index or declarations.get(register-1) != (5, index-1):
        raise ValueError('expected adjacent TEXCOORD inputs for weights and indices')
    direct = Counter((op, (a[2] >> 16) & 255) for op, a in ops
                     if op in (4, 5) and regtype(a[1]) == 0 and regtype(a[2]) == 1
                     and a[2] & 2047 == register-1 and a[0] >> 16 & 15 == 15)
    if not repeat and not ends:
        if (first != 1 or regtype(addresses[1]) != 1 or addresses[1] & 2047 != register
                or lane(addresses[1]) != 0 or direct != {(5, 0x55): 3, (4, 0): 3}):
            raise ValueError('expected three rows each weighted by y then x')
        return register, index, first, 2

    if (len(repeat) != 1 or len(ends) != 1 or repeat[0] >= ends[0] or first != 0
            or regtype(addresses[1]) != 0 or direct != {(5, 0): 3}):
        raise ValueError('expected x-weighted rows followed by one REP loop')
    rep = ops[repeat[0]][1][0]
    integers = {a[0] & 2047: a[1] for op, a in ops if op == 48}
    n = integers.get(rep & 2047)
    if regtype(rep) != 7 or n not in (2, 3):
        raise ValueError('expected REP of two or three extra influences')
    body = ops[repeat[0]+1:ends[0]]
    # Three-bone variants use MUL+ADD over yz. Four-bone variants use DP3
    # over yzw. Both select each lane in turn through the same DEF basis.
    gather = [5, 2] if n == 2 else [8]
    if [op for op, _ in body] != [2, 46, *gather, 4, 95, 2, 95, 2, 95, *gather, 4, 4, 4]:
        raise ValueError('unexpected matrix accumulation loop')
    constants = {a[0] & 2047: struct.unpack('<4f', struct.pack('<4I', *a[1:]))
                 for op, a in ops if op == 81}
    for pos, expected in ((2, register), (8 + len(gather), register-1)):
        dst, src, selector, relative = body[pos][1]
        lanes = [k for k in range(4) if dst & (1 << (16+k))] if n == 2 else range(3)
        if (regtype(src) != 1 or src & 2047 != expected or regtype(selector) != 2 or not selector & 0x2000
                or regtype(relative) != 3 or [lane(src, k) for k in lanes] != list(range(1, n+1))):
            raise ValueError('unexpected relative index or weight lanes')
        for i in range(n):
            vec = constants.get((selector & 2047)+i)
            if vec is None or [vec[lane(selector, k)] for k in lanes] != [float(i == j) for j in range(n)]:
                raise ValueError('expected identity DEF basis for relative weights')
    return register, index, first, n+1


def shader_input(data, deform=False):
    texture = b'DeformVertexPosition_DeformTexture' if deform else b'vertexTextureSkinning_matrixTexture'
    properties = b'DeformVertexPosition_DeformTextureProperties' if deform else b'vertexTextureSkinning_packedData'
    if data[2:4] != b'\xfe\xff' or texture+b'\0' not in data:
        return None
    words = struct.unpack('<%dI' % (len(data)//4), data)
    base = data.index(b'CTAB')+4
    _, _, _, count, info, _, _ = struct.unpack_from('<7I', data, base)
    packed = slot = None
    for i in range(count):
        name, regset, reg, _, _, _, _ = struct.unpack_from('<IHHHHII', data, base+info+20*i)
        label = data[base+name:data.index(b'\0', base+name)]
        if label == texture and regset == 3:
            slot = reg
        if label == properties and regset == 2:
            packed = reg
    if (slot, packed) != ((2, 48) if deform else (0, 40)):
        raise ValueError(f'unexpected palette sampler or constant {(slot, packed)}')
    declarations, hits = {}, set()
    moves = {}
    key, p = 0xcbf29ce484222325, 0
    instructions = []
    while p < len(words):
        token = words[p]
        op = token & 0xffff
        comment = p and op == 0xfffe
        n = 1 if not p else 1+((token >> 16) & 0x7fff if comment else (token >> 24) & 15)
        if p+n > len(words):
            raise ValueError('truncated shader')
        if p and not comment and not deform:
            instructions.append((op, words[p+1:p+n]))
        if not (comment and n > 1 and words[p+1] == 0x47554244):
            for byte in data[p*4:(p+n)*4]:
                key = ((key ^ byte)*0x100000001b3) & 0xffffffffffffffff
        if p and op == 31:
            usage, register = words[p+1:p+3]
            if regtype(register) == 1:
                declarations[register & 0x7ff] = (usage & 31, (usage >> 16) & 15)
        if deform and p and op == 1:
            dest, src = words[p+1:p+3]
            if regtype(dest) == 0 and regtype(src) == 1:
                for lane in range(3):
                    if dest & (1 << (16+lane)):
                        moves[dest & 0x7ff, lane] = (src & 0x7ff, (src >> (16+2*lane)) & 3)
        if deform and p and op == 4:
            args = words[p+2:p+5]
            for x, y in ((0, 1), (1, 0)):
                if regtype(args[x]) == 0 and regtype(args[y]) == 2 and args[y] & 0x7ff == packed:
                    # The three point IDs are gathered before the c48 address MAD.
                    v = [moves[args[x] & 0x7ff, k] for k in range(3)]
                    register = v[0][0]
                    usage, index = declarations[register]
                    if (v != [(register, 3), (register+1, 0), (register+1, 1)] or
                            usage != 5 or declarations[register+1] != (5, index+1)):
                        raise ValueError(f'unknown point layout {v} {declarations}')
                    hits.add((register, index, 3))
        p += n
    if not deform:
        return key, matrix_input(instructions, declarations)
    if len(hits) != 1:
        raise ValueError(f'ambiguous/missing palette input {hits}')
    return key, hits.pop()


def verify_sources(table, shaders, source):
    # Identical vertex programs are paired with many different pixel shaders.
    checked = set()
    seen = set()
    for data in shaders:
        if data in seen:
            continue
        seen.add(data)
        row = shader_input(data)
        if row:
            key, layout = row
            if table.get(key) != layout:
                raise ValueError(f'unknown or inconsistent {source} matrix input {key:016x}: {layout}')
            checked.add(key)
    if checked != table.keys():
        raise ValueError(f'{source} missing {len(table)-len(checked)} matrix inputs')


def generate(folders, deform=False, vk_boot=HOST/'cdr_vk_boot.inc', powerplays=None):
    table = {}
    observed = {}
    for folder in folders:
        trace = folder.name.startswith('drawid-run')
        for path in sorted(folder.glob('shader_*.bin' if trace else '*.bin')):
            row = shader_input(path.read_bytes(), deform)
            if row:
                key, value = row
                # Optional captures cannot replace any required game dump.
                target = observed if trace or (not deform and (key in BOOT_EXTRA or key in POWERPLAY_EXTRA)) else table
                if key in target and target[key] != value:
                    raise ValueError(f'inconsistent shader input {key:016x}')
                target[key] = value
    expected = 69 if deform else 51
    if len(table) != expected:
        raise ValueError(f'expected all {expected} game palette vertex shaders, got {len(table)}')
    if not deform:
        table.update(BOOT_EXTRA)
        counts = Counter(layout[3] for layout in table.values())
        if counts != {1: 49, 2: 28, 3: 18, 4: 21}:
            raise ValueError(f'unexpected boot matrix influence counts {counts}')
        if vk_boot is not None and vk_boot.is_file():
            verify_sources(table, boot_shaders(vk_boot), vk_boot)
        table.update(POWERPLAY_EXTRA)
        counts = Counter(layout[3] for layout in table.values())
        if counts != {1: 79, 2: 44, 3: 25, 4: 32}:
            raise ValueError(f'unexpected PowerPlay matrix influence counts {counts}')
        if powerplays is not None:
            from powerplay_shader_inputs import powerplay_shaders
            shaders = (code for _, _, _, code in powerplay_shaders(powerplays))
            verify_sources(table, shaders, powerplays)
    for key, value in observed.items():
        if table.get(key) != value:
            raise ValueError(f'unknown or inconsistent captured palette input {key:016x}: {value}')
    lines = ['/* Generated by tools/generate_palette_inputs.py; do not edit. */\n',
             'typedef struct { uint64_t key; uint8_t input_register, usage_index, component, influences; } palette_input;\n',
             'static const palette_input palette_inputs[] = {\n']
    for key, layout in sorted(table.items()):
        lines.append('    { UINT64_C(0x%016x), %s },\n' % (key, ', '.join(map(str, layout))))
    if deform:
        lines[1:3] = ['static const palette_input deform_inputs[] = {\n']
    return ''.join(lines)+'};\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dumps', nargs='+', type=Path)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--deform', action='store_true', help='generate the s2 control point input table')
    parser.add_argument('--powerplays', type=Path, help='verify all matrix inputs against the game data directory')
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if args.output is None:
        file = 'd3d9_deform_inputs.inc' if args.deform else 'd3d9_palette_inputs.inc'
        args.output = HOST/file
    if args.deform and args.powerplays:
        parser.error('--powerplays verifies only matrix inputs')
    result = generate(args.dumps, args.deform, powerplays=args.powerplays)
    if args.check:
        if args.output.read_text() != result:
            raise SystemExit('palette shader missing or stale input table; regenerate')
    else:
        args.output.write_text(result, newline='\n')
    print(result.count('UINT64_C('), 'palette shader inputs', 'verified' if args.check else 'generated')


if __name__ == '__main__':
    main()
