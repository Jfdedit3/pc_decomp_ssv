"""AI pedal assistance and touch controls (ss_brake.h, splitsecond_pad.h), as a Windows DLL (NDK clang + SDK UCRT)."""
import ctypes, math, os, subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = Path(os.environ.get('SS_TEST_OUT_DIR', str(ROOT / '.relay-scratch/p6/unit')))
OUT.mkdir(parents=True, exist_ok=True)
sdk = Path(os.environ.get('ANDROID_SDK_ROOT', Path.home() / 'AppData/Local/Android/Sdk'))
bin_dir = sdk / 'ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
ucrt = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10/Lib'
ucrt = sorted(ucrt.glob('*/ucrt/x64/ucrt.lib'))[-1]
(OUT / 'stdint.h').write_text('typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t; typedef short int16_t; typedef int int32_t;\n')
(OUT / 'string.h').write_text('typedef unsigned long long size_t; void *memset(void *,int,size_t); void *memcpy(void *,const void *,size_t);\n')
(OUT / 'math.h').write_text('#pragma once\nfloat fmaxf(float,float); float fminf(float,float); float fabsf(float); long lrintf(float); long lrint(double); double atan2(double,double); float atan2f(float,float); float sqrtf(float); float hypotf(float,float); int _finite(double);\n#define isfinite(x) _finite(x)\n')
(OUT / 'brake.c').write_text(r'''
#include "ss_brake.h"
#include "splitsecond_pad.h"
int _fltused;
void *memset(void *p,int c,size_t n) { unsigned char *b=p; for(size_t i=0;i<n;++i)b[i]=(unsigned char)c; return p; }
void *memcpy(void *p,const void *q,size_t n) { unsigned char *b=p; const unsigned char *a=q; for(size_t i=0;i<n;++i)b[i]=a[i]; return p; }
float fabsf(float f) { return f<0?-f:f; }
float hypotf(float a,float b) { return sqrtf(a*a+b*b); }
__declspec(dllexport) float step(int level,float brake,float gas,float speed,
                                const float move[2],const float nose[2],const float ahead[2],float height)
{ return ss_brake_step(level,brake,gas,speed,move,nose,ahead,height); }
__declspec(dllexport) int merge(void) {
    ss_pad_source t={0}, r; t.rt=1; t.lx=.5f;
    r=ss_pad_brake_help(t,0); if(r.rt!=1 || r.lt) return 1;
    r=ss_pad_brake_help(t,1.5f); if(r.rt || r.lt!=.5f || r.lx!=.5f) return 2;
    t.lt=1; t.rt=0; r=ss_pad_brake_help(t,1.5f); if(r.lt!=1 || r.rt) return 3;   /* the player's own brake */
    t.lt=0; r=ss_pad_brake_help(t,1.5f); if(r.lt || r.rt) return 4;              /* no gas of the port: nobody drives by touch */
    t.rt=1; r=ss_pad_brake_help(t,1); if(r.lt || r.rt) return 5;                 /* only the gas away */
    return 0;
}
''')
subprocess.run([str(bin_dir/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-c', '-O0', '-fno-builtin', '-nostdinc', '-I'+str(OUT), '-I'+str(ROOT/'android/host'), str(OUT/'brake.c'), '-o', str(OUT/'brake.obj')], check=True)
subprocess.run([str(bin_dir/'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib', '/out:'+str(OUT/'brake.dll'), str(OUT/'brake.obj'), str(ucrt)], check=True)
dll = ctypes.CDLL(str(OUT/'brake.dll'))
F = ctypes.c_float
Vec = F * 2
dll.step.argtypes = [ctypes.c_int, F, F, F, Vec, Vec, Vec, F]
dll.step.restype = F
assert dll.merge() == 0, 'the way into the input'

def step(level=2, brake=.5, gas=0, speed=50, move=(.75, 0), nose=(1, 0), ahead=(3.5, 0), height=0):
    return dll.step(level, brake, gas, speed, Vec(*move), Vec(*nose), Vec(*ahead), height)

# A coasting AI (both pedals released) must never cut the player's throttle.
for level in (1, 2, 3, 4):
    for gas in (0, .25, 1):
        assert step(level, brake=0, gas=gas) == 0, ('no AI braking', level, gas)
    for gas in (.001, .5, 1):
        assert step(level, brake=.25, gas=gas) == 0, ('AI drift initiation', level, gas)
    for brake in (.01, .125, .5, .75, 1):
        expected = 1 if level == 4 else min(2, 1 + brake * level * .5)
        actual = step(level, brake=brake)
        assert math.isclose(actual, expected, abs_tol=1e-6), (level, brake, actual, expected)
        assert step(level, brake=0) == 0, ('AI released the brake', level)
    assert step(level, speed=26.801) > 0 and step(level, height=-4) > 0 and step(level, height=1.499) > 0
    for speed in (0, 26.799, 26.8, math.nan, math.inf):
        assert step(level, speed=speed) == 0, ('slow or invalid speed', level, speed)
    for height in (-10, -4.001, 1.5, 4.01, math.nan):
        assert step(level, height=height) == 0, ('jump or other deck', level, height)
    for pedal in ('brake', 'gas'):
        for value in (-.1, 1.1, math.nan, math.inf):
            assert step(level, **{pedal: value}) == 0, ('invalid AI pedal', level, pedal, value)
    for vector in ('move', 'nose', 'ahead'):
        for value in ((0, 0), (-1, 0), (0, 1), (math.nan, 0), (math.inf, 0)):
            assert step(level, **{vector: value}) == 0, ('wrong way or missing direction', level, vector, value)
    for side in (-1, 1):
        assert step(level, nose=(math.cos(.7), side * math.sin(.7))) == 0, ('sliding', level, side)
        assert step(level, move=(0, side * .4), nose=(0, side), ahead=(0, side * 3.5)) > 0
        for vector, limit in (('nose', .92), ('ahead', .5)):
            for cosine in (limit-.001, limit+.001):
                direction = (cosine, side * math.sqrt(1 - cosine*cosine))
                assert (step(level, **{vector: direction}) > 0) == (cosine > limit), (vector, cosine, side)
for level in (-1, 0, 5):
    assert step(level) == 0, ('off or unknown level', level)
print('brake help: AI pedal strengths, saturation, release only, coasting, speed, decks, drift, wrong way and own brake passed')
