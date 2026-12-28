"""Production pad ingress, split ownership and meaningful presentation-source tests, offline."""
import ctypes, os, subprocess
from pathlib import Path
R=Path(__file__).resolve().parents[2]; O=Path(os.environ.get('SS_TEST_OUT_DIR', str(R/'.relay-scratch/pad-source-tests')))/'sources'; O.mkdir(parents=True,exist_ok=True)
src=(R/'android/host/input.c').read_text(encoding='utf-8')
block=src[src.index('static ss_pad_source pad_sources[3];'):src.index('int void_input_touch_pad(uint32_t index, uint8_t out[16])')]
sdk=Path.home()/'AppData/Local/Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
ucrt=sorted(Path('C:/Program Files (x86)/Windows Kits/10/Lib').glob('*/ucrt/x64/ucrt.lib'))[-1]
(O/'stdint.h').write_text('typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t; typedef unsigned long long uint64_t; typedef short int16_t; typedef int int32_t;\n#define UINT64_C(x) x##ULL\n')
(O/'string.h').write_text('typedef unsigned long long size_t; void *memset(void *,int,size_t); void *memcpy(void *,const void *,size_t); int strcmp(const char *,const char *); int strncmp(const char *,const char *,size_t); char *strcpy(char *,const char *); char *strcat(char *,const char *);\n')
(O/'math.h').write_text('float fmaxf(float,float); float fminf(float,float); float fabsf(float); long lrintf(float); long lrint(double); double atan2(double,double); int finite_(float);\n#define isfinite(x) 1\n')
(O/'t.c').write_text(r'''
#include "ss_pad_labels.h"
int _fltused;
void *memset(void *p,int c,size_t n) { unsigned char *b=p; for(size_t i=0;i<n;++i)b[i]=(unsigned char)c; return p; }
void *memcpy(void *p,const void *q,size_t n) { unsigned char *b=p; const unsigned char *a=q; for(size_t i=0;i<n;++i)b[i]=a[i]; return p; }
float fabsf(float f) { return f<0?-f:f; }
#define pthread_mutex_lock(m) ((void)0)
#define pthread_mutex_unlock(m) ((void)0)
#define NULL ((void*)0)
static uint64_t clock_; static uint64_t void_monotonic_ns(void) { return clock_ += 16000000; }
static struct { uint32_t frame; } *g_d3d_device;
static struct { uint16_t buttons; uint8_t vk; } menu_queue[64];
static unsigned menu_head, menu_count, menu_seen, menu_neutral; static uint64_t menu_started; static uint32_t menu_frame;
static void menu_clear(void) { menu_head=menu_count=menu_seen=menu_neutral=0; menu_started=0; }
''' + block + r'''
#define X __declspec(dllexport)
X unsigned source(void) { return ss_pad_source_get()+4*ss_pad_source_slot(); }
X int owner(void) { return ss_pad_guest_player(); }
X void pad(uint32_t b,float lx,float lt,float rt) { void_input_controller(b,lx,0,0,0,lt,rt); }
X int split(int on,int fixed,uint32_t *gas) { return void_input_split(on,fixed,gas); }
X void cancel(void) { void_input_drive_active(0); }
X void queue(uint32_t mask,int down) { void_input_pad_buttons(mask,down); }
X int read(int player,int *x,int *z) { uint8_t o[272]; int32_t v; void_input_joystick_snapshot(player,o); memcpy(&v,o,4); *x=v; memcpy(&v,o+8,4); *z=v;
  int b=0; for(int i=0;i<10;++i) if(o[48+i]) b|=1<<i; return b; }
X int xinput(uint32_t i) { uint8_t o[16]; return void_input_touch_pad_snapshot(i,o,0); }
''',encoding='utf-8')
subprocess.run([str(sdk/'clang.exe'),'--target=x86_64-pc-windows-msvc','-c','-O1','-fno-builtin','-nostdinc','-I'+str(O),'-I'+str(R/'android/host'),str(O/'t.c'),'-o',str(O/'t.obj')],check=True)
subprocess.run([str(sdk/'clang.exe'),'--target=x86_64-pc-windows-msvc','-c','-O1','-fno-builtin','-nostdinc','-I'+str(O),'-I'+str(R/'android/host'),str(R/'android/host/ss_pad_labels.c'),'-o',str(O/'labels.obj')],check=True)
subprocess.run([str(sdk/'ld.lld.exe'),'-flavor','link','/dll','/noentry','/nodefaultlib','/out:'+str(O/'t.dll'),str(O/'t.obj'),str(O/'labels.obj'),str(ucrt)],check=True)
L=ctypes.CDLL(str(O/'t.dll')); F=ctypes.c_float; L.pad.argtypes=[ctypes.c_uint32,F,F,F]
A,B,START=0x1000,0x2000,0x10; GONE=0x80000; P1=0x10000|0x40000; P2=0x20000|0x40000
def touch(b=0,x=0,lt=0,rt=0): L.pad(b,x,lt,rt)
def one(b=0,x=0,lt=0,rt=0): L.pad(P1|b,x,lt,rt)
def two(b=0,x=0,lt=0,rt=0): L.pad(P2|b,x,lt,rt)
def split(on,fixed=0):
    g=(ctypes.c_uint32*2)(); s=L.split(on,fixed,g); return s,g[0],g[1]
def rd(p):
    x,z=ctypes.c_int(),ctypes.c_int(); b=L.read(p,ctypes.byref(x),ctypes.byref(z)); return b,x.value,z.value
N=32767; checks=0
def eq(a,b,what):
    global checks; checks+=1
    assert a==b,(what,a,b)
# Presentation markers never produce guest buttons or axes.
eq(L.source(),0,'initial touch')
one(); two(); eq(L.source(),0,'attachment is neutral')
one(A); eq(L.source(),6,'first pad press')
L.pad(0x10000000,0,0,0); one(A); eq(L.source(),0,'held button cannot steal touch prompts')
one(); eq(L.source(),0,'release cannot steal touch prompts')
one(x=.29); eq(L.source(),0,'stick noise')
one(x=.31); eq(L.source(),6,'stick crosses threshold')
L.pad(0x10000001,0,0,0); one(x=.32); eq(L.source(),1,'held stick cannot steal keyboard prompts')
one(); eq(L.source(),1,'neutral cannot steal keyboard prompts')
two(B); eq(L.source(),10,'second pad press')
L.pad(0x10000|GONE,0,0,0); eq(L.source(),10,'unrelated disconnect preserves source')
L.pad(0x20000|GONE,0,0,0); eq(L.source(),0,'active disconnect restores touch')
one(rt=.31); eq(L.source(),6,'trigger crosses threshold')
L.pad(0x10000000,0,0,0); one(rt=0); eq(L.source(),0,'trigger release')
L.pad(0x10000|GONE,0,0,0); touch(); rd(0); rd(1)

# single race: merged as before, nobody on the second pad
touch(rt=1); one(x=-1); eq(rd(0),(0,-N,-N),'single merged'); eq(rd(1),(0,0,0),'no second'); eq(L.xinput(1),0,'xinput 1'); eq(L.xinput(0),1,'xinput 0')
two(A,1); eq(rd(0),(0,-N,-N),'second pad is ignored outside'); eq(rd(1),(0,0,0),'ignored'); L.pad(0x20000,0,0,0)
one(A); one(0); eq(rd(0)[0],1,'a tap between polls'); eq(rd(0)[0],0,'only once')
touch(); one()
# A chooses the split screen in the main menu and is still down when the lobby begins
one(A); eq(rd(0)[0],1,'menu accept'); eq(split(1)[0]&1,1,'pad known'); eq(rd(0)[0],0,'left player 1'); eq(rd(1)[0],0,'held A does not reach player 2')
one(0); eq(rd(1)[0],0,'released'); one(A); eq(rd(1)[0],1,'new press is player 2'); eq(L.owner(),1,'prompt source follows P2 owner'); eq(rd(0)[0],0,'not player 1'); one(0); rd(1)
# race: touch left car, pad right car, at the same time
split(1,1); touch(rt=1,x=-1); one(rt=1,x=1); eq(rd(0),(0,-N,-N),'touch = player 1'); eq(rd(1),(0,N,-N),'pad = player 2'); s=split(1,1); eq(s,(1,1,2),'log sources')
eq(L.xinput(1),1,'xinput 1 in the split screen')
L.queue(START,1); eq(rd(0)[0]>>7&1,1,'touch pause is player 1'); eq(rd(1)[0],0,'not player 2'); L.queue(START,0); rd(0)
# unplugged with the gas down: cancelInput() releases all
one(x=1,rt=1); touch(x=-1,rt=1); L.pad(0x10000,0,0,0); L.pad(0x10000|GONE,0,0,0)
eq(rd(1),(0,0,0),'no stuck gas'); eq(rd(0),(0,-N,-N),'touch drives on'); eq(split(1,1)[0],0,'the keyboard is player 2 now'); eq(rd(0),(0,-N,-N),'and still')
one(rt=1); eq(split(1,1)[0],1,'pad back = player 2 at once'); eq(rd(1)[2],-N,'it drives')
one(); eq(split(1,1)[0],1,'a quiet pad keeps the car')
L.cancel(); L.pad(0,0,0,0); L.pad(0x10000,0,0,0); eq(split(1,1)[0],1,'also after a pause (release without unplugging)')
eq(rd(1),(0,0,0),'pause lets go'); eq(rd(0),(0,0,0),'pause lets touch go')
one(rt=1); eq(rd(1)[2],-N,'pad again'); eq(rd(0)[2],0,'player 1 still');
# a second pad late: joins touch, the first one stays with player 2
two(A); eq(split(1,1)[0],7,'late'); eq(rd(1)[2],-N,'first pad stays'); two(0,1); eq(rd(0)[1],N,'late pad = player 1')
L.pad(0x20000,0,0,0); L.pad(0x20000|GONE,0,0,0); eq(split(1,1)[0],7,'late pad gone: player 2 keeps his'); touch(rt=1); eq(rd(0),(0,0,-N),'player 1 has touch'); touch()
L.pad(0x10000,0,0,0); L.pad(0x10000|GONE,0,0,0); eq(split(1,1)[0],6,'the pad of player 2 gone too: keyboard'); one(rt=1); eq(split(1,1)[0],7,'back')
# back to the main menu with a button down
two(); one(A); rd(1); split(0); eq(rd(0)[0],0,'held A does not reach the menu'); eq(rd(1),(0,0,0),'second empty'); one(0); one(A); eq(rd(0)[0],1,'single as before'); one(x=.5); eq(rd(0)[1],16384,'axis')
# two pads in the lobby: the second one is player 2, the first one drives with touch
one(); rd(0); split(1); one(A); eq(rd(1)[0],1,'only pad = 2'); two(A); eq(split(1)[0],3,'two pads'); eq(rd(1)[0],1,'press that joins counts'); eq(rd(0)[0],0,'held A of the first is not pressed again')
one(0); split(1,1); two(); one(rt=1); eq(rd(0)[2],-N,'first pad = player 1'); eq(L.owner(),0,'first prompt source follows P1 owner'); two(rt=0,lt=1); eq(rd(1)[2],N,'second pad = player 2'); eq(L.owner(),1,'second prompt source follows P2 owner')
L.pad(0x10000|GONE,0,0,0); eq(split(1,1)[0],3,'pad of player 1 gone: player 2 keeps his'); eq(rd(1)[2],N,'and drives'); touch(rt=1); eq(rd(0)[2],-N,'touch for player 1'); touch()
L.pad(0x20000|GONE,0,0,0); eq(split(1,1)[0],2,'pad of player 2 gone: keyboard'); eq(rd(1),(0,0,0),'nothing stuck'); two(A); eq(split(1,1)[0],3,'back')
split(0); eq(rd(1),(0,0,0),'end'); one(); two(); touch(); eq(rd(0),(0,0,0),'all neutral')
# unplugged outside the split screen: the next one starts with the keyboard
one(A); one(); L.pad(0x10000,0,0,0); eq(split(1)[0],0,'no pad left'); split(0)
# split screen begun by touch alone, pad comes in the race
L.pad(0x10000,0,0,0); eq(split(1)[0],0,'no pad'); split(1,1); one(rt=1); eq(split(1,1)[0],1,'pad came'); eq(rd(1)[2],-N,'= player 2')
print(checks,'checks passed')
