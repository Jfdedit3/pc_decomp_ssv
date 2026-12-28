"""Exercise production racing-line sampling, trace output and the opt-in driver with a guest-memory fixture."""
import ctypes, os, subprocess
from pathlib import Path
root = Path(__file__).resolve().parents[2]
out = Path(os.environ.get('SS_TEST_OUT_DIR', str(root/'.relay-scratch/brake-trace-tests')))
out.mkdir(parents=True, exist_ok=True)
clang = Path.home()/'AppData/Local/Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
ucrt = sorted(Path('C:/Program Files (x86)/Windows Kits/10/Lib').glob('*/ucrt/x64/ucrt.lib'))[-1]
(out/'stdint.h').write_text('typedef unsigned int uint32_t; typedef unsigned long long uint64_t;\n#define UINT64_C(x) x##ULL\n')
(out/'string.h').write_text('typedef unsigned long long size_t; void *memset(void *,int,size_t);\n')
(out/'math.h').write_text('#pragma once\nfloat fminf(float,float); float fmaxf(float,float); float fabsf(float); float sqrtf(float); float hypotf(float,float); float atan2f(float,float); int _finite(double);\n#define isfinite(x) _finite(x)\n')
(out/'stdio.h').write_text('#define EOF (-1)\ntypedef int FILE; FILE *fopen(const char *,const char *); int fscanf(FILE *,const char *,...); int fclose(FILE *); int feof(FILE *); int snprintf(char *,size_t,const char *,...);\n')
(out/'host.h').write_text(r'''
#include <stdint.h>
#include <math.h>
#include <string.h>
int __stdio_common_vsprintf(unsigned long long,char *,size_t,const char *,void *,__builtin_va_list);
#define GUEST_USER_TOP 0x1000000u
static unsigned char memory[0x10000];
#define MEM32(a) (*(uint32_t *)(memory+(a)))
#define MEM8(a) (*(unsigned char *)(memory+(a)))
#define MEMF(a) (*(float *)(memory+(a)))
static int void_vm_readable(uint32_t a,uint32_t n) { return a>0 && a+n<sizeof memory; }
static uint64_t clock_;
static uint64_t void_monotonic_ns(void) { return clock_; }
static const char *void_data_dir(void) { return "fixture"; }
static int level_, log_frames, log_jumps, scripts, readrow, ended, sent;
static float amount_, steer_, lt_, rt_=1;
static char last_log[2048];
static void void_log(const char *format,...) {
    __builtin_va_list a; __builtin_va_start(a,format);
    if(format[0]=='[' && format[7]=='f') {
        ++log_frames;
        __stdio_common_vsprintf(2,last_log,sizeof last_log,format,0,a);
    }
    __builtin_va_end(a);
}
void void_input_brake_help(float v) { amount_=v; }
float void_input_brake_steer(void) { return steer_; }
int void_input_brake_level(void) { return lt_<.5f && rt_>.5f ? level_:0; }
void void_input_brake_sample(float out[3]) { out[0]=steer_; out[1]=amount_>0?amount_-1:lt_; out[2]=amount_>0?0:rt_; }
void void_input_controller(uint32_t b,float x,float y,float rx,float ry,float lt,float rt) { ++sent; level_=b>>20; steer_=x;lt_=lt;rt_=rt; }
''')
# Compile byte-identical production sources beside the fixture headers.
(out/'ss_brake.c').write_bytes((root/'android/host/ss_brake.c').read_bytes())
(out/'ss_brake.h').write_bytes((root/'android/host/ss_brake.h').read_bytes())
(out/'fixture.c').write_text(r'''
#include "ss_brake.c"
int _fltused;
void *memset(void *p,int c,size_t n) { unsigned char *b=p;for(size_t i=0;i<n;++i)b[i]=(unsigned char)c;return p; }
float hypotf(float a,float b) { return sqrtf(a*a+b*b); }
float fabsf(float f) { return f<0?-f:f; }
int snprintf(char *p,size_t n,const char *format,...) {
    __builtin_va_list a;__builtin_va_start(a,format);
    int result=__stdio_common_vsprintf(2,p,n,format,0,a);__builtin_va_end(a);return result;
}
FILE *fopen(const char *p,const char *m) { if(p[14]=='p')return 0;readrow=0;ended=0;return scripts?&scripts:0; }
int feof(FILE *f) { return ended; }
int fclose(FILE *f) { return 0; }
int fscanf(FILE *f,const char *format,...) {
    __builtin_va_list a;__builtin_va_start(a,format);
    if(readrow==0) { *__builtin_va_arg(a,float*)=scripts==2?500:scripts==4?150:0; ++readrow;__builtin_va_end(a);return 1; }
    if(scripts==3 && readrow==2) { __builtin_va_end(a);return 3; }
    if(readrow>2) { ended=1;__builtin_va_end(a);return -1; }
    *__builtin_va_arg(a,float*)=readrow==1?0:.1f;
    *__builtin_va_arg(a,float*)=.5f;
    *__builtin_va_arg(a,float*)=readrow==1?1:0;
    *__builtin_va_arg(a,float*)=0;
    *__builtin_va_arg(a,int*)=0;
    ++readrow;__builtin_va_end(a);return 5;
}
#define X __declspec(dllexport)
X void setup(int script) {
    ss_brake_update(0,0,0); memset(memory,0,sizeof memory); scripts=script;sent=0;
    MEM32(0x10BC)=0x2000;MEM32(0x1014)=0x2100;MEM32(0x2018)=0x2200;MEM32(0x2014)=1;
    MEM32(0x2200)=0x2300;MEM32(0x2318)=0x2400;MEM32(0x2400)=0x2500;
    MEM32(0x251C)=0x3000;MEM32(0x2518)=0x2800;MEM32(0x2510)=1;MEM32(0x250C)=0x2900;
    MEM32(0x2800)=0x2900;MEM32(0x2900)=FOLLOW_LINE;
    MEMF(0x3038)=1;MEMF(0x3000+SPEED)=115;
    level_=4;lt_=0;rt_=1;clock_=1000000000;log_frames=0;
}
X float tick(float y,int mode,int logging,int driving,int curve,int follow) {
    level_=mode;MEMF(0x3008)+=.75f;MEMF(0x300C)=0;
    MEM32(0x2900)=follow?FOLLOW_LINE:0;
    for(unsigned k=0;k<LINE;++k) {
        uint32_t p=0x2900+32+k*POINT;float d=k*3.5f;
        MEMF(p)=d;MEMF(p+4)=y;MEMF(p+8)=curve?d*d/60:0;
    }
    clock_+=16666667;ss_brake_update(0x1000,driving,logging);return amount_;
}
X void advance(int ms) { clock_+=(uint64_t)ms*1000000; }
X int frames(void) { return log_frames; }
X int controls(void) { return sent; }
X int active(void) { return test.active; }
X const char *trace(void) { return last_log; }
X int position_gate(void) {
    setup(1);test.checked=1;test.active=1;test.position=1;test.gas=1;test.count=2;
    test.point[0]=10;test.point[1]=0;test.point[2]=2;test.time[1]=.1f;
    test.lt[0]=1;test.steer[0]=.5f;
    test_drive(clock_,105*.44704f,0,0,(float[2]){1,0});
    if(test.start || rt_!=0 || lt_!=0)return 1;
    clock_+=33000000;test_drive(clock_,97*.44704f,0,0,(float[2]){1,0});
    if(test.start || rt_!=1)return 2;
    clock_+=33000000;test_drive(clock_,100*.44704f,10,0,(float[2]){1,0});
    if(!test.start || lt_!=1 || steer_!=.5f)return 3;
    clock_+=200000000;test_drive(clock_,90*.44704f,15,0,(float[2]){1,0});
    return test.active || lt_!=0 || rt_!=0 ? 4:0;
}
X int scoring_drift(void) {
    setup(0);
    MEM32(0x10EC)=0x5000;MEM32(0x5004)=1;MEM32(0x5008)=0x5100;
    MEM32(0x5100)=0x5200;MEM32(0x5200)=0xC22EB8;
    for(int i=0;i<10;++i)tick(0,4,1,1,1,1);
    if(score_drift(0x1000)!=0 || amount_!=1)return 1;
    MEM8(0x5240)=1;tick(0,4,1,1,1,1);
    if(score_drift(0x1000)!=1 || amount_!=0 || !have)return 2;
    MEM8(0x5240)=0;
    for(int i=0;i<10;++i)tick(0,4,1,1,1,1);
    if(amount_!=1)return 3;
    MEM32(0x5200)=0;return score_drift(0x1000)==-1?0:4;
}
''')
subprocess.run([str(clang/'clang.exe'),'--target=x86_64-pc-windows-msvc','-c','-O0','-fno-builtin','-nostdinc','-I'+str(out),str(out/'fixture.c'),'-o',str(out/'fixture.obj')],check=True)
subprocess.run([str(clang/'ld.lld.exe'),'-flavor','link','/dll','/noentry','/nodefaultlib','/out:'+str(out/'fixture.dll'),str(out/'fixture.obj'),str(ucrt)],check=True)
dll=ctypes.CDLL(str(out/'fixture.dll')); dll.tick.argtypes=[ctypes.c_float,*[ctypes.c_int]*5];dll.tick.restype=ctypes.c_float
def tick(y=0,mode=4,logging=1,driving=1,curve=1,follow=1):return dll.tick(y,mode,logging,driving,curve,follow)
dll.setup(0)
for _ in range(10): a=tick()
assert a==1, ('release mode follows production plan',a)
assert dll.frames()==10, 'trace every simulated frame'
dll.trace.restype=ctypes.c_char_p
trace=dll.trace().decode()
assert all(field in trace for field in ('t=','xyz=','mph=','lt=','rt=','need=','wide=','corner=','ys=')), trace
assert tick(y=10)==0 and tick(y=-10)==0, 'reject decks above and below'
assert 'jump=1' in dll.trace().decode(), 'log rejected height jumps too'
dll.setup(0)
for _ in range(10):a=tick(mode=2)
assert a>1, 'legacy normal mode still brakes'
assert tick(driving=0)==0, 'no assist during countdown/pause'
dll.setup(0)
for _ in range(10):a=tick()
assert a>0
dll.advance(2100)
assert tick(follow=0)==0, 'expired cached line rejected'
dll.setup(0)
for _ in range(10):a=tick()
cached=[]
for _ in range(21):
    dll.advance(84); cached.append(tick(follow=0))
assert any(cached[:5]) and not any(cached[-2:]), 'line expires even with regular frames'
dll.setup(0)
for _ in range(10):a=tick(curve=0,mode=0)
assert a==0 and dll.frames()==10, 'off mode still supplies physics trace'
dll.setup(1);tick(logging=0)
assert dll.controls()==0, 'test file cannot drive without explicit debug flag'
tick();assert dll.active()==1 and dll.controls()>0, 'opt-in script executes'
dll.advance(200);tick();assert dll.active()==0, 'script completion releases controls'
dll.setup(1);tick();tick(driving=0);assert dll.active()==0, 'pause/countdown aborts script'
dll.setup(2);tick();assert dll.active()==0, 'invalid speed script rejected'
dll.setup(3);tick();assert dll.active()==0, 'partial final script row rejected'
dll.setup(4);tick();assert dll.active()==1
dll.advance(241000);tick();assert dll.active()==0, 'unreachable launch speed still has a hard timeout'
assert dll.position_gate()==0, 'position gate holds 98-102 mph approach, arms at the same place and releases at completion'
assert dll.scoring_drift()==0, 'the original drift scorer suppresses help, preserves the line and rejects unrelated objects'
print('brake trace: production plan, both decks, all-frame/off-mode logs, cache expiry, release/normal, debug-only driver, completion, pause and malformed script passed')
