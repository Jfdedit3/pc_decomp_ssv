"""PC check of the C timing code with replayed tick/interval fixtures. No game launch.

The 30/60 steady fixtures reproduce the grant/cadence pairs in the supplied
slow-motion investigation; uneven 45 Hz and hitch fixtures are synthetic.
"""
import ctypes as C
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SDK = Path(os.environ.get('ANDROID_SDK_ROOT', Path.home() / 'AppData/Local/Android/Sdk'))
CLANG = SDK / 'ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'


def run():
    with tempfile.TemporaryDirectory(prefix='fps-check-', dir=ROOT / 'build') as temp:
        dll = Path(temp) / 'fps_time.dll'
        obj = Path(temp) / 'fps_time.obj'
        subprocess.run([str(CLANG), '--target=x86_64-pc-windows-msvc', '-O2', '-c',
                        str(ROOT / 'tools/test_fps_time.c'), '-o', str(obj)], check=True)
        subprocess.run([str(CLANG.with_name('ld.lld.exe')), '-flavor', 'link', '/dll',
                        '/noentry', '/nodefaultlib', str(obj), '/out:' + str(dll)], check=True)
        lib = C.CDLL(str(dll))
        lib.take.argtypes = [C.POINTER(C.c_longlong), C.c_uint]
        lib.take.restype = C.c_uint
        lib.scale.argtypes = [C.c_uint, C.c_int, C.c_int, C.c_int, C.c_int]
        lib.scale.restype = C.c_float
        lib.whole.argtypes = [C.POINTER(C.c_float), C.c_float]
        lib.whole.restype = C.c_uint
        lib.due.argtypes = [C.c_ulonglong, C.c_ulonglong]
        lib.replay_fast.argtypes = [C.c_double]
        print('limit slow option scope game/wall AI/game-second pictures/wall')
        cases = 0
        for limit in (30, 45, 60):
            for slow in (False, True):
                for enabled in (False, True):
                    for scope in ('solo', 'split', 'network', 'stepping', 'replay'):
                        # 12 seconds closes the 45 Hz three-frame grant phase.
                        smooth = enabled and slow and scope == 'solo'
                        cadence = 30 if slow and not smooth else limit
                        balance = C.c_longlong(500000000)
                        units = ai_at = ai = ticks = timeline = 0
                        rem = C.c_float(0)
                        for frame in range(cadence * 12):
                            # Exact rational interval replay, no OS sleep jitter.
                            ns = (frame + 1) * 1000000000 // cadence - frame * 1000000000 // cadence
                            balance.value += ns * 60
                            n = lib.take(C.byref(balance), 2 if slow and not smooth else 1)
                            final = 1 if slow else n
                            k = lib.scale(n, enabled and slow, scope == 'solo', scope == 'stepping', scope == 'replay')
                            played = final * k
                            ticks += played
                            units += int(played * 2)
                            timeline += lib.whole(C.byref(rem), played)
                            if smooth:
                                if lib.due(units, ai_at):
                                    ai += 1
                                    ai_at = units
                            elif slow or limit == 30:
                                ai += 1
                            elif lib.due(units, ai_at):
                                ai += 1
                                ai_at = units
                        seconds = ticks / 60
                        expected = 0.5 if slow else 1.0
                        assert abs(seconds / 12 - expected) < 0.002, (limit, slow, enabled, scope, seconds)
                        # Legacy slow motion deliberately keeps its original AI cadence.
                        expected_ai = 60 if slow and not smooth else 30
                        assert abs(ai / seconds - expected_ai) < 0.2, (limit, slow, enabled, scope, ai, seconds)
                        assert abs(timeline - ticks) < 1
                        cases += 1
                        if scope == 'solo':
                            print(limit, int(slow), int(enabled), scope, f'{seconds/12:.3f}', f'{ai/seconds:.2f}', cadence)
        # Remainder conservation, catch-up cap/debt, signed rounding allowance.
        r = C.c_float(0)
        assert [lib.whole(C.byref(r), x) for x in (0.5, 1, 0.5)] == [0, 1, 1]
        for debt, minimum, expected in ((-100000000, 1, 1), (10000000000, 1, 4), (1500000000, 2, 2)):
            b = C.c_longlong(debt)
            assert lib.take(C.byref(b), minimum) == expected
            assert b.value <= 4500000000
        assert not lib.replay_fast(0.5) and lib.replay_fast(1.0) and not lib.replay_fast(0.75)
        fixtures = json.loads((ROOT / 'tools/fps_tick_windows.json').read_text(encoding='utf-8'))
        for window in fixtures['windows']:
            for enabled in (False, True):
                balance = C.c_longlong(500000000)
                units = ai_at = ai = 0
                for _ in range(window['frames']):
                    grant = window['grant_per_frame']
                    balance.value += grant * 1000000000
                    assert lib.take(C.byref(balance), grant) == grant
                    # The enabled 60 Hz path divides each recorded two-credit
                    # slow picture into two independent one-credit pictures.
                    pictures = grant if enabled and window['slow'] else 1
                    for _ in range(pictures):
                        played = 0.5 if pictures == 2 else window['final_per_frame']
                        units += int(2 * played)
                        if lib.due(units, ai_at):
                            ai += 1
                            ai_at = units
                seconds = units / 120
                expected = 0.5 if window['slow'] else 1
                assert abs(seconds / window['wall_seconds'] - expected) < 0.002
                assert ai == units // 4
        print(f'PASS: {cases} combinations; four recorded tick windows; timeline carry, debt cap, replay hold guard')
        # Explicit unload permits Windows TemporaryDirectory cleanup.
        handle = lib._handle
        del lib
        C.windll.kernel32.FreeLibrary.argtypes = [C.c_void_p]
        C.windll.kernel32.FreeLibrary(handle)


if __name__ == '__main__':
    run()
