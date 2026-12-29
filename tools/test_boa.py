"""Offline behavior checks for retail graphics wrappers and the ported streak decoder."""
import ctypes as C
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import re

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'


def check_deband():
    host = ROOT / 'android/host'
    boa = (host / 'd3d9_boa.inc').read_text(encoding='utf-8')
    post = (host / 'd3d9_glpost.inc').read_text(encoding='utf-8')
    # Evaluate the actual GLSL expressions componentwise, including their operator.
    expressions = [re.search(r'linear \? "([^"]+)"', boa)[1],
                   re.search(r'L \+= vec3\(boa_noise\(\)\) ([^;]+);', post)[1]]
    def encode(v):
        v = min(1.0, max(0.0, v))
        return 12.92 * v if v <= .0031308 else 1.055 * v ** (1 / 2.4) - .055
    def check(expression):
        scalar = expression.replace('vec3(', '(').replace('ps_oC0.rgb', 'L')
        code = compile('L + n ' + scalar, '<shader-deband>', 'eval')
        worst = 0
        for L in (0, .0005, .005, .05, .2, .5, 1):
            raw = [eval(code, {'__builtins__': {}, 'max': max, 'pow': pow},
                        {'L': L, 'n': (i / 1000 - .5) / 255}) for i in range(1001)]
            assert all(math.isfinite(v) for v in raw), (L, expression)
            steps = [(encode(v) - encode(L)) * 255 for v in raw]
            worst = max(worst, max(map(abs, steps)))
            assert min(steps) >= -.53 and max(steps) <= .53, (L, min(steps), max(steps))
            if min(raw) >= 0 and max(raw) <= 1:
                assert abs(sum(steps) / len(steps)) <= .1, (L, sum(steps) / len(steps))
        return worst
    for expression in expressions:
        worst = check(expression)
        # Regression sensitivity: the previous division must fail numerically.
        try:
            check(expression.replace('* max(2.2749', '/ max(2.2749', 1))
        except AssertionError:
            pass
        else:
            raise AssertionError('old deband expression unexpectedly passed')
    print(f'PASS: both shader deband expressions, seven luminances, max deviation {worst:.4f} steps; old division rejected')


def check_filter_bounds():
    text = (ROOT / 'android/host/d3d9_boa.inc').read_text(encoding='utf-8')
    expression = re.search(r'vec2 boa_uv\(vec2 uv\).*?return ([^;]+);', text)[1]
    expression = expression.replace('ps_c110.xy', 'offset').replace('ps_c110.zw', 'size')
    clamp = lambda value, low, high: min(high, max(low, value))
    for pixels in (720, 1280):
        h = .5 / pixels
        for offset, size in ((0, 1), (0, .5), (.5, .5)):
            for edge in (offset+h, offset+size-h):
                # Cover the FXAA span search (including diagonals) and CAS neighbours.
                for tap in (-32, -24, -1, 0, 1, 24, 32):
                    uv = edge + tap / pixels
                    value = eval(expression, {'__builtins__': {}, 'clamp': clamp, 'max': max},
                                 dict(offset=offset, size=size, h=h, uv=uv))
                    assert offset+h <= value <= offset+size-h, (offset, size, uv, value)
    assert all('boa_uv(' in line for line in text.splitlines() if 'textureLod(ps_s10,' in line)
    print('PASS: actual FXAA/CAS UV clamp expression, both split axes/views, neighbours and span/final taps')


def run():
    check_deband()
    check_filter_bounds()
    with tempfile.TemporaryDirectory(prefix='boa-check-') as name:
        work = Path(name)
        support = r'''
#include <stdint.h>
#include <stddef.h>
static uint8_t vm[16 << 20];
uint32_t g_ecx, g_esp;
float test_scale = 1.0f;
double (*test_pow)(double, double);
#define GPTR(a) (vm + (a))
#define MEM32(a) (*(uint32_t *)GPTR(a))
#define MEM8(a) (*GPTR(a))
#define MEMF(a) (*(float *)GPTR(a))
#define PTHREAD_ONCE_INIT 0
typedef int pthread_once_t;
static void pthread_once(int *p, void (*f)(void)) { if (!*p) { *p=1; f(); } }
#define snprintf(...) 0
static char *getenv(const char *s) { (void)s; return 0; }
static int atoi(const char *s) { (void)s; return 0; }
static void void_log(const char *s, ...) { (void)s; }
static uint32_t void_heap_alloc(uint32_t h, uint32_t n, int zero) { (void)h; (void)n; (void)zero; return 0xe00000; }
float port_fps_frame_scale(void) { return test_scale; }
static float fminf(float a,float b) { return a<b?a:b; }
static float fmaxf(float a,float b) { return a>b?a:b; }
static double fmin(double a,double b) { return a<b?a:b; }
static double fmax(double a,double b) { return a>b?a:b; }
#define pow test_pow
void *memcpy(void *d, const void *s, size_t n) { volatile unsigned char *a=d; const volatile unsigned char *b=s; for(size_t i=0;i<n;++i)a[i]=b[i]; return d; }
uint8_t *test_memory(void) { return vm; }
int _fltused;
'''
        text = (ROOT / 'android/host/ss_boa.c').read_text(encoding='utf-8')
        text = text.replace('_Thread_local', '').replace('#include "host.h"', support).replace('#include <stdlib.h>', '').replace('#include <math.h>', '')
        # Host-only algorithm check uses static scratch to avoid freestanding Windows stack probes.
        text += (ROOT / 'android/host/streak_rebuild.c').read_text(encoding='utf-8').replace('#include <string.h>', '').replace('int full[kStreakH]', 'static int full[kStreakH]').replace('int rows[4][kStreakW]', 'static int rows[4][kStreakW]')
        source = work / 'boa.c'; source.write_text(text, encoding='utf-8')
        subprocess.run([str(BIN/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-mno-stack-arg-probe', '-fno-builtin', '-O2', '-I'+str(ROOT/'android/host'), '-c', str(source), '-o', str(work/'boa.obj')], check=True)
        exports = ['ss_boa_get','ss_boa_set','ss_boa_present','ss_boa_motion_blur','ss_boa_grade',
                   'ss_boa_shadow_high_setup','ss_boa_shadow_medium_setup','ss_boa_shadow_high_compare','ss_boa_shadow_medium_compare',
                   'ss_boa_shadow_high_fit','ss_boa_shadow_medium_fit','g_ecx','g_esp','test_scale','test_pow','test_memory',
                   'StreakRebuild','StreakInterleaved','StreakHash']
        subprocess.run([str(BIN/'ld.lld.exe'), '-flavor','link','/dll','/noentry','/nodefaultlib', *('/export:'+x for x in exports), '/out:'+str(work/'boa.dll'), str(work/'boa.obj')], check=True)
        lib = C.CDLL(str(work/'boa.dll')); lib.test_memory.restype = C.c_void_p
        lib.StreakInterleaved.restype = C.c_bool
        mem = (C.c_ubyte * (16 << 20)).from_address(lib.test_memory())
        def u32(a,v=None):
            if v is not None: struct.pack_into('<I',mem,a,v)
            return struct.unpack_from('<I',mem,a)[0]
        def f32(a,v=None):
            if v is not None: struct.pack_into('<f',mem,a,v)
            return struct.unpack_from('<f',mem,a)[0]
        ecx=C.c_uint32.in_dll(lib,'g_ecx'); esp=C.c_uint32.in_dll(lib,'g_esp')
        cbtype=C.CFUNCTYPE(None)
        observed=[]
        @cbtype
        def observe_blur(): observed.append(f32(0x2014))
        assert [lib.ss_boa_get(i) for i in range(12)] == [0,1,1,1,1,1,0,0,0,100,100,0]
        ecx.value=0x1000;u32(0x1004,0x4000);mem[0x4008]=1
        u32(0x1014,0x2000);f32(0x2014,0.3)
        scale=C.c_float.in_dll(lib,'test_scale')
        for mode,s in [(0,0),(0,1),(0,.5),(0,0),(0,.1),(0,0),(1,.5),(2,.5),(0,.25),(0,.125)]:
            lib.ss_boa_set(0,mode);scale.value=s;lib.ss_boa_motion_blur(observe_blur)
            assert abs(f32(0x2014)-.3)<1e-6
        assert len(observed)==10
        assert all(abs(a-b)<1e-6 for a,b in zip(observed,[.3,.3,.6,.6,1.2,1.2,.3,0,1.2,1.2]))
        # Disabled passes and null parameters call through without touching low memory.
        for enabled,p in ((0,0x2000),(0,0),(1,0)):
            mem[0x4008]=enabled;u32(0x1014,p)
            lib.ss_boa_set(0,2);lib.ss_boa_set(1,0);lib.ss_boa_set(2,0)
            before=bytes(mem[:0x4000]);observed.clear()
            @cbtype
            def untouched(): observed.append(bytes(mem[:0x4000]) == before)
            lib.ss_boa_motion_blur(untouched);lib.ss_boa_grade(untouched)
            assert observed==[True,True] and bytes(mem[:0x4000])==before
        mem[0x4008]=1
        for p in (0x2000,0x3000):
            u32(0x1014,p)
            for o,v in [(0x48,.2),(0x4c,.4),(0x2c,.6)]: f32(p+o,v)
            lib.ss_boa_set(1,0);lib.ss_boa_set(2,0);observed.clear()
            @cbtype
            def grade(): observed.extend(f32(p+o) for o in (0x48,0x4c,0x2c))
            lib.ss_boa_grade(grade);assert observed==[0,0,0]
            assert all(abs(f32(p+o)-v)<1e-6 for o,v in [(0x48,.2),(0x4c,.4),(0x2c,.6)])
        mem[0xd0c724]=mem[0xd2d548]=1;mem[0xd7e6d4]=0
        lib.ss_boa_set(3,0);lib.ss_boa_set(4,0);lib.ss_boa_present()
        assert [mem[x] for x in (0xd0c724,0xd2d548,0xd7e6d4)]==[0,0,1]
        lib.ss_boa_set(3,1);lib.ss_boa_set(4,1);lib.ss_boa_present()
        assert [mem[x] for x in (0xd0c724,0xd2d548,0xd7e6d4)]==[1,1,0]
        # A level reload updates title values; going back to PC restores those values.
        u32(0xd2d4c0,3);f32(0xd2d4d0,30);lib.ss_boa_set(11,1);lib.ss_boa_present()
        assert u32(0xd2d4c0)==31 and f32(0xd2d4d0)==200
        u32(0xd2d4c0,4);f32(0xd2d4d0,40);lib.ss_boa_present();lib.ss_boa_set(11,0);lib.ss_boa_present()
        assert u32(0xd2d4c0)==4 and f32(0xd2d4d0)==40
        lib.ss_boa_set(9,125);lib.ss_boa_set(10,150)
        for tier in ('high','medium'):
            for kind,prefix in [('setup',16),('compare',0)]:
                esp.value=0x10000;u32(esp.value+4,0x5000)
                for o,v in [(4,300),(8,100),(16,1.56)]:f32(0x5000+prefix+o,v)
                observed.clear()
                @cbtype
                def record():
                    cp=u32(0x10004);observed.extend(f32(cp+prefix+o) for o in (4,8,16));esp.value+=8
                getattr(lib,'ss_boa_shadow_'+tier+'_'+kind)(record)
                assert all(abs(a-b)<1e-5 for a,b in zip(observed,[450,150,1.95]))
                assert u32(0x10004)==0x5000 and f32(0x5000+prefix+4)==300
        import math
        powcb=C.CFUNCTYPE(C.c_double,C.c_double,C.c_double)(math.pow)
        C.c_void_p.in_dll(lib,'test_pow').value=C.cast(powcb,C.c_void_p).value
        for tier,r,w in [('high',0xf04,0xf0c),('medium',0xa94,0xa9c)]:
            ecx.value=0x6000;u32(0x6370,3);f32(0x6000+r,450);f32(0x6000+w,.8);observed.clear()
            @cbtype
            def fit():observed.append(f32(0x6000+w))
            getattr(lib,'ss_boa_shadow_'+tier+'_fit')(fit)
            assert .8<observed[0]<=.98 and abs(f32(0x6000+w)-.8)<1e-6
            old=.8*300**(1/3)+.2*(1+299/3)
            new=observed[0]*450**(1/3)+(1-observed[0])*(1+449/3)
            assert abs(old-new)<1e-4
        # Synthetic damaged volume: transparent seam and streaks in both halves.
        sl=bytearray(4*32768)
        for s in range(4):
            for y in list(range(2,30))+list(range(34,62)):
                for x in range(64):struct.pack_into('<HHI',sl,s*32768+y*512+x*8,0xffe0,0xf800,0)
        inp=C.create_string_buffer(bytes(sl));out=C.create_string_buffer(16*32768)
        assert lib.StreakInterleaved(inp)==1
        lib.StreakRebuild(inp,out)
        for s in range(4):
            for half in range(2):
                f=4*s+half
                for y in range(32):
                    assert out.raw[f*32768+2*y*512:f*32768+(2*y+1)*512]==sl[s*32768+(half*32+y)*512:s*32768+(half*32+y+1)*512]
        assert any(out.raw[2*32768:4*32768])
        # Every player-facing field and choice has the complete language set.
        spec=json.loads((ROOT/'android/port.json').read_text(encoding='utf-8'))
        for row in spec['options']:
            if row['key'] in ('motion_blur','vignette','screen_gradient','lens_flare','explosion_shake','anisotropy','aa','sharpen','shadow_softness','shadow_distance','opponent_cars'):
                for field in ('title','hint'): assert set(row[field])==set(spec['app']['languages'])
                for choice in row['choices']:assert set(choice['title'])==set(spec['app']['languages'])
        import _ctypes
        _ctypes.FreeLibrary(lib._handle)
        print('PASS: blur rates/restoration, both view parameter blocks, effects restore, level reload, shadow records/classes/first split, streak rows, seven languages')

if __name__=='__main__':run()
