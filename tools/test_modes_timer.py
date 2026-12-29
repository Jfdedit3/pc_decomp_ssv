"""Desktop regression for the production Deadline tick and Onslaught HUD languages.

Run python -B tools/test_modes_timer.py. No game data or Android device required.
"""
import ctypes
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

# Isolate the actual ss_modes_tick hook. The guest stub models the
# TimeTrialPlus profile (all four optional countdown rewards disabled).
PRELUDE = r"""
#include <stdint.h>
typedef union { uint32_t u; float f; unsigned char b; } Cell;
static Cell vm[2048];
#define MEM32(p) vm[(p)/4].u
#define MEMF(p) vm[(p)/4].f
#define MEM8(p) vm[(p)/4].b
#define fminf(a,b) ((a)<(b)?(a):(b))
#define fmaxf(a,b) ((a)>(b)?(a):(b))
#define void_log(...) ((void)0)
static uint32_t g_esp, g_ecx;
static int active, expired, last_second, ss_modes_drawing;
static int enabled, racing, checks, calls;
static float limit, freeze, award;
static double elapsed;
enum { SELF=64, CAR=256, OUT=768, STACK=1024 };
#define LEFT MEMF(OUT+12)
#define PREV MEMF(OUT+16)
static void pickups(void) { ++checks; freeze += award; award = 0; }
static void guest(void) {
    ++calls;
    MEM8(OUT + 4) = enabled;                         /* 4454A2 */
    if (enabled) {
        PREV = LEFT;                               /* 4454C9 */
        if (racing) {                              /* 4454D4 */
            LEFT -= MEMF(g_esp + 4);                /* 4454F8 */
            if (LEFT < 0) LEFT = 0;                /* 4457EA */
        }
    }
    g_esp += 8;                                    /* ret 4 */
    MEMF(g_esp + 4) = 0.125f;                     /* stale stack read trap */
}
int _fltused;
"""

CASES = r"""
static void reset(float left) {
    active = enabled = racing = ss_modes_drawing = 1;
    expired = checks = calls = 0;
    limit = 65; LEFT = PREV = left;
    freeze = award = 0; elapsed = 0;
    MEM32(SELF + 0x2c) = OUT; MEM32(SELF + 0x30) = CAR;
    MEM32(CAR + 0x118) = 0;
}
static void tick(float step) {
    g_ecx = SELF; g_esp = STACK; MEMF(STACK + 4) = step;
    ss_modes_tick(guest);
}
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
int run_test(int hz, float bonus) {
    const float step = 1.f / hz;
    /* A pickup 1 ms before expiry must consume a complete step per tick. */
    reset(.001f); award = bonus;
    tick(step);
    CHECK(LEFT == .001f && !expired && freeze == bonus - step && elapsed == step);

    /* A paused world may still call Update with a positive argument. */
    float remaining = freeze;
    racing = 0;
    for (int i = 0; i < hz; ++i) tick(step);
    racing = 1;
    tick(0);
    enabled = 0; PREV = 60; tick(step);             /* stale previous time */
    enabled = 1;
    CHECK(checks == 1 && elapsed == step && freeze == remaining && LEFT == .001f);
    CHECK(calls == hz + 3 && !expired && ss_modes_drawing);
    int total = (int)(bonus * hz);
    for (int i = 1; i < total; ++i) tick(step);
    CHECK(!expired && LEFT > 0 && LEFT <= .001f);
    tick(step);
    CHECK(expired && LEFT == 0 && !ss_modes_drawing && checks == total + 1);
    CHECK(elapsed == (double)step * (total + 1));
    tick(step);
    CHECK(checks == total + 1);                   /* never collect after expiry */

    reset(.005f); freeze = .014f; tick(.016f);
    CHECK(LEFT > .00299f && LEFT < .00301f && freeze == 0);
    reset(.001f); tick(step);
    CHECK(expired && LEFT == 0 && checks == 1);   /* no pickup */
    reset(30); award = bonus; tick(0); tick(0);
    CHECK(checks == 0 && elapsed == 0 && LEFT == 30 && award == bonus);
    MEM32(CAR + 0x118) = 1; tick(step);           /* dummy opponent */
    CHECK(checks == 0 && calls == 3 && LEFT == 30 - step && elapsed == 0);
    reset(30); active = 0; tick(step);            /* unrelated game mode */
    CHECK(LEFT == 30 - step && calls == 1 && !checks && elapsed == 0);
    return 0;
}
"""


def run():
    host = ROOT / "android/host"
    source = (host / "ss_modes.c").read_text(encoding="utf-8")
    tick = re.search(r"^void ss_modes_tick\(.*?^\}", source, re.S | re.M)[0]
    with tempfile.TemporaryDirectory(prefix="ss-mode-tick-") as work:
        folder = Path(work)
        (folder / "test.c").write_text(PRELUDE + tick + CASES, encoding="utf-8")
        if os.name == "nt":
            sdk = Path(os.environ["LOCALAPPDATA"]) / "Android/Sdk"
            ndk = Path(os.environ.get("ANDROID_NDK_HOME", sdk / "ndk/30.0.16248370"))
            llvm = ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin"
            subprocess.run([llvm / "clang.exe", "--target=x86_64-pc-windows-msvc", "-ffreestanding",
                            "-O2", "-c", "test.c", "-o", "test.obj"], cwd=folder, check=True, timeout=30)
            subprocess.run([llvm / "ld.lld.exe", "-flavor", "link", "/dll", "/noentry", "/nodefaultlib",
                            "/export:run_test", "/out:test.dll", "test.obj"], cwd=folder, check=True, timeout=30)
        else:
            subprocess.run(["cc", "-O2", "-shared", "-fPIC", "test.c", "-o", "test.dll"],
                           cwd=folder, check=True, timeout=30)
        lib = ctypes.CDLL(str(folder / "test.dll"))
        try:
            lib.run_test.argtypes = [ctypes.c_int, ctypes.c_float]
            for hz in (30, 60, 120, 240):
                for bonus in (0.5, 2.0):
                    line = lib.run_test(hz, bonus)
                    if line:
                        failed = (folder / "test.c").read_text(encoding="utf-8").splitlines()[line - 1]
                        raise AssertionError((hz, bonus, failed.strip()))
        finally:
            if os.name == "nt":
                import _ctypes
                _ctypes.FreeLibrary(lib._handle)

    java = ROOT / "android/app/src/org/splitsecond/port/GameLanguage.java"
    langs = re.search(r"String\[\] VALUES = \{(.*?)\}", java.read_text(encoding="utf-8"))[1]
    air = (host / "ss_modes_air.inc").read_text(encoding="utf-8")
    labels = re.search(r"const waves\[\] = \{(.*?)\}", air)[1]
    expected = {"system": "WAVES", "english": "WAVES", "french": "VAGUES", "italian": "ONDATE",
                "german": "WELLEN", "spanish": "OLEADAS", "russian": "ВОЛНЫ", "polish": "FALE"}
    assert re.findall('"([^"]+)"', labels) == [expected[k] for k in re.findall('"([^"]+)"', langs)]
    print("PASS Deadline at 30/60/120/240 Hz, pause, zero steps, timeout, dummy cars and Onslaught LANG")


if __name__ == "__main__":
    run()
