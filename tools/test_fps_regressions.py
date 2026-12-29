"""Compile production scheduler/wrappers and selected lifted bodies into PC DLLs.

No game launch. Real generated request selection, event-list lifecycle and fifth
manager loop run with deterministic leaf doubles; physics effects remain device QA.
"""
import ctypes as C
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLANG = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'


def body(source, name):
    match = re.search(r'(?:void|unsigned) ' + name + r'\([^\n]*\)\s*\{.*?^}', source, re.M | re.S)
    assert match, name
    return match.group()


def git_source(rev, path):
    return subprocess.check_output(['git', 'show', f'{rev}:{path}'], cwd=ROOT, text=True)


def generated_body(tu, name):
    lines = []
    with (ROOT / f'generated/splitsecond/functions_{tu}.c').open() as source:
        for line in source:
            if line.startswith(f'void sub_{name}(void) {{') or lines:
                lines.append(line)
                if line.startswith('}'):
                    return ''.join(lines)
    raise AssertionError('missing generated function: ' + name)


def build(folder, revision):
    path = 'android/host/fps_unlock.c'
    source = (ROOT / path).read_text() if revision == 'current' else git_source(revision, path)
    hooks = ((ROOT / 'tools/build_android.py').read_text() if revision == 'current'
             else git_source(revision, 'tools/build_android.py'))
    fixture = (ROOT / 'tools/test_fps_regressions.c').read_text()
    parts = [(ROOT / 'android/host/fps_time.h').read_text()]
    names = ('port_fps_present',) if revision == 'fda0c56' else ('port_fps_present', 'ss_fps_replay', 'ss_fps_timeline')
    if revision == 'fda0c56':
        # Only the scheduler is compared; baseline has no optional wrappers.
        parts += ['struct timeline_phase { uint32_t manager; float remainder; };',
                  'static struct timeline_phase timelines[64];',
                  'void ss_fps_replay(void (*f)(void)) { f(); }',
                  'void ss_fps_timeline(void (*f)(void)) { f(); }']
    else:
        parts += [source[source.index('struct timeline_phase {'):source.index('void ss_fps_start(')]]
    parts += [body(source, n) for n in names]
    if 'void ss_fps_replay_request(' in source:
        parts += [body(source, 'ss_fps_replay_request')]
    for tu, name in (('0225', '007BBEC0'), ('0076', '00581E00'), ('0076', '00582220')):
        parts += [generated_body(tu, name)]
    for macro, addr, wrapper in (('REQUEST_DISPATCH', '007BBEC0', 'ss_fps_replay_request'),
                                 ('FIFTH_DISPATCH', '00582220', 'ss_fps_timeline')):
        mapped = re.search(r'0x' + addr + r':\s*"' + wrapper + r'"', hooks)
        parts += [f'#define {macro}(f) ' + (f'{wrapper}(f)' if mapped else 'f()')]
    fixture = fixture.replace('/* PRODUCTION */', '\n'.join(parts))
    cfile = folder / (revision + '.c')
    cfile.write_text(fixture)
    obj, dll = cfile.with_suffix('.obj'), cfile.with_suffix('.dll')
    subprocess.run([str(CLANG), '--target=x86_64-pc-windows-msvc', '-O2', '-fno-builtin',
                    '-Werror=implicit-function-declaration', '-c', str(cfile), '-o', str(obj)], check=True)
    subprocess.run([str(CLANG.with_name('ld.lld.exe')), '-flavor', 'link', '/dll', '/noentry',
                    '/nodefaultlib', str(obj), '/out:' + str(dll)], check=True)
    lib = C.CDLL(str(dll))
    lib.picture.argtypes = [C.c_uint, C.c_int, C.c_int]
    lib.request.argtypes = [C.c_uint, C.c_uint, C.c_uint]
    return lib


def off_sequence(lib):
    result = []
    for cap in (30, 40, 45, 50, 60):
        for slow, replay in ((0, 0), (1, 0), (0, 1), (1, 1)):
            lib.reset(cap, 0)
            sequence = []
            for frame in range(240):
                # Include dropped frames and exact rational wall intervals.
                ns = ((frame + 1) * 10**9 // cap - frame * 10**9 // cap)
                if frame % 31 == 0:
                    ns *= 3
                sequence.append(lib.picture(ns, slow, replay))
            result.append(sequence)
    return result


def check_ring(lib):
    for cap in (30, 45, 60, 120):
        lib.reset(cap, 0)
        for first in (0, 1, 179, 359):
            for requested in (0, 1, 359, 360, 361, 720, 1440, 0x7FFFFFFF):
                span = lib.request(requested, cap, first)
                assert span <= min(requested, 360), (cap, first, requested, span)
                # Every pose age lies among the 360 still-resident tick IDs.
                latest_tick = 10000
                ring = {t % 360: t for t in range(latest_tick - 359, latest_tick + 1)}
                for age in range(span):
                    tick = latest_tick - age
                    assert ring[tick % 360] == tick


def check_contacts(lib):
    lib.reset(60, 1)
    total = 0
    for contacts in (1, 0, 2, 1, 0, 3):
        total += contacts
        value = lib.contact_update(contacts)
        assert value & 255 == total, ('lost contact', value, total)
        assert (value >> 8) & 255 == total, ('doubled event', value, total)
        assert value >> 16 == 16, ('stack', value)


def check_quarters(lib):
    lib.reset(120, 1)
    lib.quarter_mode()
    total = 0
    for contacts in (1, 0, 2, 1, 0, 3) * 20:
        total += contacts
        value = lib.contact_update(contacts)
        assert value & 255 == total & 255, ('quarter contact', value, total)
        assert (value >> 8) & 255 == total & 255, ('quarter effect', value, total)
        assert value >> 16 == 16, ('quarter stack', value)
    lib.reset(120, 1)
    lib.quarter_mode()
    ticks = 0
    for n in (1, 1, 2, 1, 3, 1, 1) * 20:
        ticks += n
        value = lib.fifth_update(n)
        assert value & 65535 == ticks // 4, ('quarter timeline', value, ticks)
        assert value >> 16 == 12, ('quarter ret 8', value)


def check_fifth(lib):
    lib.reset(60, 1)
    cars = 0
    for tick in (1, 1, 2, 1, 3, 1, 1):
        cars += tick
        value = lib.fifth_update(tick)
        assert value & 65535 == cars // 2, (value, cars)
        assert value >> 16 == 12, ('ret 8', value)


def run():
    with tempfile.TemporaryDirectory(prefix='fps-regression-', dir=ROOT / 'build') as temp:
        libs = {}
        try:
            for rev in ('current', '04856d6', 'fda0c56'):
                libs[rev] = build(Path(temp), rev)
            reference = off_sequence(libs['fda0c56'])
            tests = [('option-off tick sequences including slow replay', lambda lib: _equal(off_sequence(lib), reference)),
                     ('pose ring duration', check_ring), ('contact and event lifecycle', check_contacts),
                     ('fifth timeline and ret 8', check_fifth),
                     ('120 slow quarter contacts and fifth timeline', check_quarters)]
            for label, test in tests:
                test(libs['current'])
                try:
                    test(libs['04856d6'])
                except AssertionError:
                    print('PASS:', label, '(04856d6 fails)')
                else:
                    raise AssertionError('regression did not fail on 04856d6: ' + label)
            lib = libs['current']
            lib.reset(60, 1)
            assert lib.retry_picture() == 1
            assert lib.leave_race() == 0
            lib.reset(60, 0)
            for _ in range(180):
                lib.picture(16666667, 0, 1)
            assert 2 <= lib.logs() <= 5, lib.logs()
            print('PASS: retry preserves flags, leaving race clears fraction, bounded option-off replay logs')
        finally:
            C.windll.kernel32.FreeLibrary.argtypes = [C.c_void_p]
            for lib in libs.values():
                C.windll.kernel32.FreeLibrary(lib._handle)


def _equal(a, b):
    assert a == b, 'tick sequences differ from fda0c56'


if __name__ == '__main__':
    run()
