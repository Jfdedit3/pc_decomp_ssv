"""Run the Instant Replay camera and input tests on a Windows x64 host.

Use --root for the candidate (or integrated source), --integration for the
generated game C and original button map, and --out for a NEW report directory.
Only the report persists. The guest code is passed to the NDK clang via stdin.
"""
import argparse
import ast
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile


def body(src, name):
    head = 'void sub_' + name + '(void) {'
    if src.count(head) != 1:
        raise ValueError(f'expected one {head}')
    i = src.index(head)
    return src[i:src.index('\n}', i) + 2] + '\n'


def span(src, begin, end):
    lines = src.splitlines(keepends=True)
    lo, = [i for i, line in enumerate(lines) if '/* 0x' + begin + ':' in line]
    hi, = [i for i, line in enumerate(lines) if '/* 0x' + end + ':' in line]
    if lo > hi:
        raise ValueError(f'invalid block {begin}..{end}')
    return ''.join(lines[lo:hi + 1])


def hook(root, camera):
    # Apply the production source transform in isolation. Do not import or
    # run the rest of build_android.py or its build environment.
    build = ast.parse((root / 'tools/build_android.py').read_bytes())
    scope = {}
    for node in build.body:
        if isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name):
            key = node.targets[0].id
            if key in ('NATIVE_KERNELS', 'NATIVE_BLOCKS'):
                scope[key] = ast.literal_eval(node.value)
        if isinstance(node, ast.FunctionDef) and node.name == 'native_kernels':
            exec(ast.unparse(node), scope)
    seen = set()
    header = b'#include "functions.h"\n'
    result = scope['native_kernels'](header + camera.encode(), seen).decode()
    if seen != {0xAB2D30} or 'ss_replay_camera(sub_00AB2D30_lifted);' not in result:
        raise ValueError('missing or ambiguous camera wrapper')
    return result.split('\n', 1)[1]


def constants(integration):
    # Read only the scalar constants needed for this fixture. Primary IR
    # binding, action-table slot, dispatch addresses and float thresholds.
    with (integration / 'original/dump/SplitSecond.image.bin').open('rb') as image:
        def word(address):
            image.seek(address - 0x400000)
            return struct.unpack('<I', image.read(4))[0]

        base = 0xCFABF8 + word(0xBAA658) * 20
        record = [word(base + i) for i in range(0, 20, 4)]
        if record != [0x33, 0x50, 4, 0, 0]:
            raise ValueError(f'unexpected IR binding {record}')
        values = {0xBA291C + 4: 0x40ED50, 0xC5EDA4 + 12: 0xAB2D30, 0xBA0EC8: 0x3f000000,
                  0xBA0B20: 0x3f800000, 0xD513E0: 0x3e4ccccd, 0xD513F0: 0x3f000000}
        for variation in range(3):
            values[0xD519D8 + 0x74 * variation + 11 * 4] = record[0]
        if any(word(addr) != value for addr, value in values.items()):
            raise ValueError('unexpected guest camera or input constants')
    lines = [f'    MEM32(0x{addr:X}) = 0x{v:X}u;' for addr, v in values.items()]
    lines.extend(f'    MEM32(BINDING + {4*i}) = {v};' for i, v in enumerate(record))
    return '\n'.join(lines)


def fixture(root, integration):
    def game(unit, name):
        path = integration / f'generated/splitsecond/functions_{unit:04}.c'
        return body(path.read_text(encoding='utf-8'), name)

    def host(name):
        return (root / 'android/host' / name).read_text(encoding='utf-8')

    # Use the actual host pad conversion, race snapshot, JNI tap and camera
    # wrapper. Only substitute system headers and the platform services.
    pad = (integration / 'android/host/splitsecond_pad.h').read_text(encoding='utf-8')
    pad = re.sub(r'^#include .+$', '', pad, flags=re.M)
    race = re.sub(r'^#include (?!\"ss_replay\.inc\").+$', '', host('ss_race.c'), flags=re.M)
    include = '#include "ss_replay.inc"'
    if race.count(include) != 1:
        raise ValueError('missing or duplicate replay include')
    race = race.replace(include, host('ss_replay.inc'))
    # Only the digital-button branch is reachable here. Trap on other
    # paths, which require x87 operations outside the scope of this test.
    digital = game(4, '0040DEC0')
    digital = digital[:digital.index('L_0040DF1A:')] + 'L_0040DF1A: __builtin_trap();\n}\n'
    poll = game(4, '0040ED50')
    for start, end in [('EDE5', 'EE54'), ('EE89', 'EF0B'), ('EF54', 'EFD6')]:
        poll = (poll[:poll.index('L_0040' + start + ':')] +
                'L_0040' + start + ': __builtin_trap();\n' + poll[poll.index('L_0040' + end + ':'):])
    producer = game(374, '00ABB2D0')
    prelude = game(370, '00A9A450')
    parts = dict(PAD=pad, RACE=race, CONSTANTS=constants(integration),
                 INPUT=digital + game(5, '004106A0') + poll + game(374, '00ABB260'),
                 READ=span(producer, '00ABB50B', '00ABB527'),
                 COPY=span(game(37, '004C1090'), '004C1204', '004C120A'),
                 CLEAR=span(prelude, '00A9A47D', '00A9A4B0'),
                 DISPATCH=span(prelude, '00A9A4D9', '00A9A4E3'),
                 CAMERA=hook(root, game(373, '00AB2D30')))
    for part in ('CAMERA', 'INPUT'):
        code = parts[part]
        missing = set(re.findall(r'goto (L_\w+)', code)) - set(re.findall(r'^(L_\w+):', code, re.M))
        if missing:
            raise ValueError(f'unbound guest labels {missing}')
    template = Path(__file__).with_name('instant_replay_fixture.c.in').read_text(encoding='utf-8')
    for key, code in parts.items():
        marker = '@' + key + '@'
        if template.count(marker) != 1:
            raise ValueError(marker)
        template = template.replace(marker, code)
    if re.search(r'@[A-Z]+@', template):
        raise ValueError('unbound fixture section')
    return template


def run(args, source, report):
    ndk = args.ndk_bin
    if not ndk:
        ndk = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
    ndk = ndk.resolve()
    cases = re.findall(r'^\s*CASE\("([^"]+)"\);', source, re.M)
    if not cases or len(set(cases)) != len(cases):
        raise ValueError('missing or duplicate test names')
    report.update(ndk=str(ndk), cases=cases, sha256=hashlib.sha256(source.encode()).hexdigest())
    with tempfile.TemporaryDirectory(prefix='replay-', dir=args.out) as temp:
        work = Path(temp)
        obj = work / 'camera.obj'
        exe = work / 'camera.exe'
        report['stage'] = 'compile'
        subprocess.run([ndk / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-std=c11', '-ffreestanding',
                        '-fno-math-errno', '-fno-strict-aliasing', '-mno-stack-arg-probe', '-msse4.1',
                        '-O1', '-x', 'c', '-c', '-', '-o', obj],
                       input=source.encode(), cwd=work, check=True, timeout=90)
        report['stage'] = 'link'
        subprocess.run([ndk / 'ld.lld.exe', '-flavor', 'link', '/subsystem:console', '/nodefaultlib',
                        '/entry:main', '/threads:1', '/out:' + str(exe), obj], cwd=work, check=True, timeout=45)
        report['stage'] = 'run'
        result = subprocess.run([exe], cwd=work, timeout=20)
        report['returncode'] = rc = result.returncode
        if rc:
            group, line = divmod(rc, 65536)
            if 1 <= group <= len(cases) and 1 <= line <= len(source.splitlines()):
                statement = source.splitlines()[line - 1].strip()
                report.update(failed=cases[group - 1], line=line, statement=statement)
                raise AssertionError(f'{cases[group - 1]}, fixture line {line}: {statement}')
            result.check_returncode()  # Never treat a trap as an assertion.
    report.update(stage='passed', passed=True)
    print(f'PASS: {len(cases)} Instant Replay cases, guest camera 00AB2D30, playback call 00A9B9C0')
    print('Fixture SHA256', report['sha256'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('root', 'integration', 'out'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--ndk-bin', type=Path)
    args = parser.parse_args()
    if sys.platform != 'win32':
        parser.error('requires a Windows x64 host')
    if args.out.exists() or args.out.is_symlink():
        parser.error('--out must be a new directory')
    args.out = args.out.absolute()
    args.out.mkdir(parents=True, exist_ok=False)
    report = dict(root=str(args.root.resolve()), integration=str(args.integration.resolve()),
                  passed=False, stage='assemble')
    try:
        run(args, fixture(args.root, args.integration), report)
    finally:
        path = args.out / 'instant_replay.json'
        with path.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2)
        print(path, flush=True)


if __name__ == '__main__':
    main()
