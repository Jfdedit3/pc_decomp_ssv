"""Exercise the actual deadline pacer and presentation timestamps on a 120 Hz screen."""
import ctypes as C
from pathlib import Path
import re
import subprocess
import tempfile
from test_fps_regressions import ROOT, CLANG


def function(source,name):
    match=re.search(r'(?:void|double|float|unsigned|int) '+name+r'\([^\n]*\)\s*\{.*?^}',source,re.M|re.S)
    assert match,name
    return match.group()


def build(folder,mutation=''):
    host=ROOT/'android/host';gl=(host/'d3d9_gl.c').read_text(encoding='utf-8')
    parts=[function(gl,name) for name in ('effective_frame_limit','limiter_paces_display',
           'limiter_period_seconds','presentation_cadence','effective_swap_interval','d3d_gl_frame_pace',
           'schedule_presentation','gl_fps_allowed','d3d_gl_set_frame_rate')]
    android=(host/'android_main.c').read_text(encoding='utf-8')
    parts.append(function(android,'port_fps_allowed'))
    parts.append(function(android,'configure_fps'))
    pack=(host/'d3d9_progpack.inc').read_text(encoding='utf-8')
    budget=pack[pack.index('int fps = port_fps_effective();'):pack.index('last = start;',pack.index('int fps = port_fps_effective();'))].strip()
    scene=(host/'ss_scene.c').read_text(encoding='utf-8')
    lines=scene[scene.index('int fps = port_fps_effective();'):scene.index('return h < lines')].strip()
    code=r'''
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
typedef long long time_t;
struct timespec {time_t tv_sec;long tv_nsec;};
int _fltused;
#define NULL ((void*)0)
#define CLOCK_MONOTONIC 1
#define TIMER_ABSTIME 1
#define EINTR 4
#define atomic_load(p) (*(p))
#define atomic_store(p,v) (*(p)=(v))
#define atomic_exchange(p,v) ((*(p))?(*(p)=v,1):0)
#define fabs(x) ((x)<0?-(x):(x))
#define fabsf(x) fabs(x)
#define sqrt(x) __builtin_sqrt(x)
#define roundf(x) ((float)(int)((x)+0.5f))
#define lround(x) ((long)((x)+0.5))
#define isfinite(x) __builtin_isfinite(x)
#define EINVAL 22
#define errno 1
#define snprintf(...) ((void)0)
#define setenv(...) 0
#define pthread_mutex_lock(...) ((void)0)
#define pthread_mutex_unlock(...) ((void)0)
static int game_started=1,native_target;
static float selected_fps,display_max_refresh=120;
static void port_fps_set_target(int fps) {native_target=fps;}
void crashday_adpf_set_target(float fps) {(void)fps;}
typedef uint64_t EGLnsecsANDROID;
typedef int (*presentation_time_fn)(int,int,uint64_t);
#define EGL_EXTENSIONS 0
#define eglQueryString(...) NULL
#define strstr(...) NULL
#define eglGetProcAddress(...) NULL
static int egl_presentation_checked=1,egl_display,egl_surface;
static uint64_t present_target_ns,actual_target;
static int present(int d,int s,uint64_t t) {actual_target=t;return 1;}
static presentation_time_fn egl_presentation_time=present;
static float frame_limit=120;
static int effective=60,egl_swap_interval=1,pace_restart,window_mode=1,surface_live=1;
static uint64_t frame_deadline_ns,frame_period_ns,fake_now=1000000000;
static uint32_t display_refresh(void) {return 120;}
static int port_fps_effective(void) {return native_target > 60 && effective==60 ? 60 : native_target;}
static int port_fps_target(void) {return (int)frame_limit;}
static uint64_t void_perf_now_ns(void) {return fake_now;}
static uint64_t pace_slack_ns(float fps,uint32_t rate) {(void)fps;(void)rate;return 0;}
static int void_machine_is_owned(void) {return 0;}
static void void_blocking_begin(void) {}
static void void_blocking_end(void) {}
static void void_log(const char *text,...) {(void)text;}
static int clock_nanosleep(int clock,int flags,const struct timespec *t,void *rest) {
 (void)clock;(void)flags;(void)rest;fake_now=t->tv_sec*1000000000ULL+t->tv_nsec;return 0;
}
'''+ '\n'.join(parts)+r'''
__declspec(dllexport) uint64_t period(int configured,int actual) {
 display_max_refresh=120;
 if(configure_fps((float)configured) || native_target!=frame_limit) return 0;
 effective=actual;d3d_gl_frame_pace();return frame_period_ns;
}
__declspec(dllexport) int launch(int cap,int max_hz_x100) {
 display_max_refresh=max_hz_x100*.01f;
 if(configure_fps((float)cap) || native_target!=frame_limit || frame_limit!=selected_fps) return -1;
 return native_target;
}
__declspec(dllexport) uint64_t timestamp(void) {
 actual_target=0; schedule_presentation(effective_swap_interval()); return actual_target;
}
__declspec(dllexport) uint64_t elapsed(int count) {
 uint64_t start=fake_now;
 while(count--) d3d_gl_frame_pace();
 return fake_now-start;
}
__declspec(dllexport) int swap(void) {return effective_swap_interval();}
__declspec(dllexport) unsigned cadence(void) {return presentation_cadence(effective_frame_limit(),display_refresh());}
__declspec(dllexport) uint64_t warm_budget(void) {uint64_t budget=2000000;BUDGET return budget;}
__declspec(dllexport) int resolution(int lines) {LINES return lines;}
'''.replace('BUDGET',budget).replace('LINES',lines)
    replacements={
        'effective':('return configured > 60.0f ? (float)port_fps_effective() : configured;','return configured;'),
        'budget':(budget,'(void)budget;'),
        'resolution':(lines,'(void)lines;'),
    }
    if mutation:
        before,after=replacements[mutation];assert before in code;code=code.replace(before,after)
    path=folder/(mutation or 'current');source=path.with_suffix('.c');obj=path.with_suffix('.obj');dll=path.with_suffix('.dll')
    source.write_text(code,encoding='utf-8')
    subprocess.run([str(CLANG),'--target=x86_64-pc-windows-msvc','-O2','-fno-builtin','-fno-math-errno','-c',str(source),'-o',str(obj)],check=True,timeout=40)
    subprocess.run([str(CLANG.with_name('ld.lld.exe')),'-flavor','link','/dll','/noentry','/nodefaultlib',str(obj),'/out:'+str(dll)],check=True,timeout=20)
    lib=C.CDLL(str(dll));lib.period.restype=lib.warm_budget.restype=lib.timestamp.restype=lib.elapsed.restype=C.c_ulonglong
    return lib


def check(lib):
    for cap in (75,90,120):
        for panel in (6000,7499,7500,8994,9000,11890,11988,12000,14400):
            assert lib.launch(cap,panel)==(cap if panel>=100*(cap-1) else 60),(cap,panel)
    assert 16600000<lib.period(120,60)<16800000
    assert lib.swap()==2 and lib.cadence()==2 and lib.warm_budget()==2000000
    assert 8300000<lib.period(120,120)<8400000
    assert lib.swap()==1 and lib.cadence()==0 and lib.warm_budget()==1000000
    assert (lib.resolution(864)/864)**2<=.5
    assert 16600000<lib.period(120,60)<16800000
    assert lib.swap()==2 and lib.resolution(864)==864
    for cap in (75,90):
        assert lib.period(cap,cap)==10**9//cap
        assert lib.swap()==1 and lib.cadence()==0
        assert lib.warm_budget()==2_000_000*60//cap
        assert lib.resolution(864)==int(864*(60/cap)**.5)
        assert abs(lib.elapsed(10*cap)-10**10)<10*cap
        stamps=[]
        for i in range(cap+1):
            lib.elapsed(1)
            stamps.append(lib.timestamp())
        assert stamps[0] and set(y-x for x,y in zip(stamps,stamps[1:]))=={10**9//cap}
        # Sample these requests at 120 Hz, with a nonzero starting phase.
        slots=[(t-stamps[0]+1_000_000)*120//10**9 for t in stamps]
        assert slots[-1]==120 and set(y-x for x,y in zip(slots,slots[1:]))=={1,2}
        assert lib.period(cap,60)==10**9//60 and lib.swap()==2
        assert lib.timestamp()==0 and lib.warm_budget()==2_000_000 and lib.resolution(864)==864
    assert lib.period(80,80)==10**9//60
    for rate in (30,40,45,50,60):
        assert abs(lib.period(rate,120)-10**9/rate)<50000
        assert lib.resolution(864)==864


def run():
    from _ctypes import FreeLibrary
    with tempfile.TemporaryDirectory(prefix='fps120-pacing-',dir=ROOT/'build') as temp:
        libs=[]
        try:
            folder=Path(temp);lib=build(folder);libs.append(lib);check(lib)
            for mutation in ('effective','budget','resolution'):
                lib=build(folder,mutation);libs.append(lib)
                try: check(lib)
                except AssertionError: pass
                else: raise AssertionError('mutation survived: '+mutation)
        finally:
            for lib in libs: FreeLibrary(lib._handle)
    print('PASS: 75/90 caps on 120 Hz, 10 s deadlines and 1/2-refresh timestamps, 120 and old limits, fallback, warm-up budget and resolution; three mutations fail')


if __name__=='__main__': run()
