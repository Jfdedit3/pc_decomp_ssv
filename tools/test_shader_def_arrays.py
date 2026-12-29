"""Check GLES DEF uploads against the shader bytecode and the shipped program pack.

Run with Python 3 on a host with MSVC or a C11 compiler. Inputs stay read-only.
"""
import argparse
from collections import Counter
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

TOOLS = Path(__file__).resolve().parent
HOST = TOOLS.parent / 'android/host'
sys.path.insert(0, str(TOOLS))
from build_program_pack import read_pack
from build_shaderlib import fnv
from powerplay_shader_inputs import powerplay_shaders

DECL = re.compile(rb'uniform vec4 (vs_const_array_(\d+)_(\d+))\[(\d+)\];')


def programs():
    """Pair final GLSL with its normalized SM3 by key, independent of array order."""
    packed = [r for r in read_pack(HOST/'program_pack.bin') if b'vs_const_array_' in r['vs']]
    keys = {r['vs_key'] for r in packed}
    if not keys:
        raise ValueError('no VS constant arrays in program pack')
    by_key = {}
    for _, _, _, code in powerplay_shaders(TOOLS.parent/'original/game-from-103/data'):
        key = fnv(code)
        if key in by_key and by_key[key] != code:
            raise ValueError(f'ambiguous shader key {key:016x}')
        by_key[key] = code
    missing = keys.difference(by_key)
    if missing:
        raise ValueError(f'no local SM3 for {[f"{key:016x}" for key in sorted(missing)]}')
    for r in packed:
        yield r, by_key[r['vs_key']]


def definitions(code):
    """Index the original float4 literals by D3D register, preserving their bits."""
    words = struct.unpack(f'<{len(code)//4}I', code)
    result = {}
    i = 1
    while i < len(words):
        token = words[i]
        op = token & 65535
        if op == 65535:
            return result
        n = (token >> 16) & 32767 if op == 65534 else (token >> 24) & 15
        if op == 81:
            reg = words[i+1] & 2047
            if n != 5 or reg in result:
                raise ValueError('unexpected DEF')
            result[reg] = code[(i+2)*4:(i+6)*4]
        i += n + 1
    raise ValueError('missing END')


def case(code, source, name, values=b'', location=0):
    return struct.pack('<IIIiI', len(code), len(source), len(name), location, len(values)//16) + (
        code + source + name + values)


def cases():
    cases, keys, arrays = [], set(), Counter()
    for r, code in programs():
        source = r['vs']
        (name, base, size, elements), = DECL.findall(source)
        base, size = int(base), int(size)
        if not size or size != int(elements) or source.count(name) < 2:
            raise ValueError(f'unexpected or unused declaration {name!r}')
        literals = definitions(code)
        values = b''.join(literals[base+i] for i in range(size))
        cases.append(case(code, source, name, values, len(cases) % 17))
        arrays[name.decode()] += 1
        keys.add(r['vs_key'])
    print(f'{len(cases)} programs, {len(keys)} vertex shaders, {dict(sorted(arrays.items()))}', flush=True)
    # Negative cases mutate only copies of an actual program. Missing END,
    # missing DEF, a non-constant destination and a short literal must not
    # produce a partial upload. An inactive uniform returns location -1.
    first = code.index(struct.pack('<I', 0x05000051), 4)
    dst = struct.unpack_from('<I', code, first + 4)[0]
    cases += [
        case(code, source, name, values, -1),
        case(code, b'void main(){}', b''),
        case(code[:-4], source, name),
        case(code[:-1], source, name),
        case(code[:first+16], source, name),
        case(code[:first] + code[first+24:], source, name),
        case(code[:first+4] + struct.pack('<I', dst & ~0x70000000) + code[first+8:], source, name),
        case(code[:first] + struct.pack('<I', 0x04000051) + code[first+4:], source, name),
        case(b'\x00\x03\xff\xff' + code[4:], source, name),
        case(code, b'uniform vec4 vs_const_array_0_2[3];', b''),
        case(code, b'uniform vec4 vs_const_array_255_2[2];', b''),
    ]
    return struct.pack('<I', len(cases)) + b''.join(cases)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--vcvars', type=Path, default=Path(os.environ.get(
        'ProgramFiles(x86)', 'C:/Program Files (x86)')) /
        'Microsoft Visual Studio/2022/BuildTools/VC/Auxiliary/Build/vcvars64.bat')
    args = parser.parse_args()
    data = cases()
    shader = (HOST/'d3d9_shader.c').read_text(encoding='utf-8')
    link = shader.split('static program_t *link_program(', 1)[1].split('\n}', 1)[0]
    bind = re.search(r'd3d_bind_def_arrays\(\s*p->gl\s*,\s*vs\s*\)', link)
    if not bind or not (link.index('binary_load(') < link.index('glLinkProgram(') <
                        link.index('glUseProgram(p->gl)') < bind.start()):
        raise ValueError('missing post-link and post-cache DEF initialization')
    with tempfile.TemporaryDirectory(prefix='shader-def-') as name:
        work = Path(name)
        fixture = TOOLS/'shader_def_arrays_fixture.c'
        binary = work/'fixture.exe'
        if os.name == 'nt':
            (work/'build.cmd').write_text(
                '@echo off\ncall "' + str(args.vcvars) + '" >nul\nif errorlevel 1 exit /b 1\n'
                'cl /nologo /std:c11 /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /I"' + str(HOST) +
                '" "' + str(fixture) + '" /Fo"%~dp0fixture.obj" /Fe:"%~dp0fixture.exe"\n')
            cmd = ['cmd.exe', '/d', '/c', str(work/'build.cmd')]
        else:
            cmd = [os.environ.get('CC', 'cc'), '-std=c11', '-O2', '-I', str(HOST),
                   str(fixture), '-o', str(binary)]
        # A compiler helper can retain its current directory after cl exits.
        subprocess.run(cmd, check=True, timeout=60)
        subprocess.run([str(binary)], check=True, input=data, timeout=20)
    print('PASS: GL locations, all DEF values, packed program coverage and invalid inputs')


if __name__ == '__main__':
    main()
