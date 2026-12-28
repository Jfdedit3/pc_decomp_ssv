"""Brake help before corners (android/host/ss_brake.h, splitsecond_pad.h) on made-up roads, as a Windows DLL (NDK clang + SDK UCRT)."""
import ctypes, math, os, re, subprocess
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
(OUT / 'math.h').write_text('#pragma once\nfloat fmaxf(float,float); float fminf(float,float); float fabsf(float); long lrintf(float); long lrint(double); double atan2(double,double); float atan2f(float,float); float sqrtf(float); float hypotf(float,float);\n')
numbers = re.search(r'ss_brake_numbers\[SS_NUMBERS\] = (\{.*?\});', (ROOT / 'android/host/ss_brake.c').read_text(encoding='utf-8'))[1]   # the shipped ones
(OUT / 'brake.c').write_text(f'#define NUMBERS {numbers}\n' + r'''
#include "ss_brake.h"
#include "splitsecond_pad.h"
int _fltused;
void *memset(void *p,int c,size_t n) { unsigned char *b=p; for(size_t i=0;i<n;++i)b[i]=(unsigned char)c; return p; }
void *memcpy(void *p,const void *q,size_t n) { unsigned char *b=p; const unsigned char *a=q; for(size_t i=0;i<n;++i)b[i]=a[i]; return p; }
float fabsf(float f) { return f<0?-f:f; }
float hypotf(float a,float b) { return sqrtf(a*a+b*b); }
__declspec(dllexport) float step(ss_brake_state *s,const float (*line)[2],float x,float z,float speed,const float *move,const float *nose,const float *ahead,float height,float steer,float dt,int level,float *corner)
{ static const float numbers[SS_NUMBERS]=NUMBERS; float help=ss_brake_step(s,numbers,line,20,x,z,speed,move,nose,ahead,height,steer,dt,level,corner); return help>0?help-1+1e-3f:0; }
__declspec(dllexport) int merge(void) {
    ss_pad_source t={0}, r; t.rt=1; t.lx=.5f;
    r=ss_pad_brake_help(t,0); if(r.rt!=1 || r.lt) return 1;
    r=ss_pad_brake_help(t,1.5f); if(r.rt || r.lt!=.5f || r.lx!=.5f) return 2;
    t.lt=1; t.rt=0; r=ss_pad_brake_help(t,1.5f); if(r.lt!=1 || r.rt) return 3;   /* the player's own brake */
    t.lt=0; r=ss_pad_brake_help(t,1.5f); if(r.lt || r.rt) return 4;              /* no gas of the port: nobody drives by touch */
    t.rt=1; r=ss_pad_brake_help(t,1); if(r.lt || r.rt) return 5;                 /* only the gas away */
    return 0;
}
__declspec(dllexport) int interrupt(const float (*line)[2],int level,float height,float slide) {
    static const float numbers[SS_NUMBERS]=NUMBERS;
    ss_brake_state s={100,100,0,1}; float move[2]={1,0}, nose[2]={1,slide}, ahead[2]={1,0};
    float help=ss_brake_step(&s,numbers,line,20,0,0,50,move,nose,ahead,height,0,1.f/60,level,0);
    return help!=0 || s.on!=0 || s.need!=0 || s.wide!=0;
}
''')
subprocess.run([str(bin_dir/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-c', '-O0', '-fno-builtin', '-nostdinc', '-I'+str(OUT), '-I'+str(ROOT/'android/host'), str(OUT/'brake.c'), '-o', str(OUT/'brake.obj')], check=True)
subprocess.run([str(bin_dir/'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib', '/out:'+str(OUT/'brake.dll'), str(OUT/'brake.obj'), str(ucrt)], check=True)
dll = ctypes.CDLL(str(OUT/'brake.dll'))
F = ctypes.c_float
dll.step.restype = F
assert dll.merge() == 0, 'the way into the input'
MPH = .44704

def road(*parts):
    """(length, radius) pieces, radius 0 = straight, minus = to the other side; a point every 0.25 m"""
    x = z = h = 0.; out = []
    for length, radius in parts:
        for _ in range(int(length / .25)):
            out.append((x, z, h)); x += .25 * math.cos(h); z += .25 * math.sin(h); h += .25 / radius if radius else 0
    return out

def drive(way, mph, level=2, height=0., steer=0., slide=0., backwards=False, broken=False, brake=16., gas=2., wide=0.):
    """the car stays on the road (wide: it goes that much, in radians, off the road's way); returns (metre, mph, brake) for each frame at 60 a second"""
    state, corner, s, v, log = (F * 4)(), (F * 2)(), 0., mph * MPH, []
    while s / .25 + 300 < len(way):
        start = int(s // 3.6 * 3.6 / .25)                      # the game lays its line anew every point
        line = (F * 2 * 20)(*[(F * 2)(*way[start + int(k * 3.6 / .25)][:2]) for k in range(20)])
        if broken: line[12][0], line[12][1] = 5000., -5000.
        x, z, h = way[int(s / .25)]
        if backwards: h += math.pi
        d = v / 60
        move, nose, ahead = (F*2)(d * math.cos(h + wide), d * math.sin(h + wide)), (F*2)(math.cos(h + wide + slide), math.sin(h + wide + slide)), (F*2)(line[1][0] - line[0][0], line[1][1] - line[0][1])
        amount = dll.step(state, line, F(x), F(z), F(v), move, nose, ahead, F(height), F(steer), F(1 / 60), level, corner)
        log.append((s, v / MPH, amount)); v += (-brake * amount if amount else gas if v < 54 else 0) / 60; s += d
    return log

straight, bend = road((700, 0)), lambda r, l=60, side=1: road((250, 0), (l, side * r), (250, 0))
braked = lambda log: [e for e in log if e[2] > 0]
at = lambda log, metre: min(log, key=lambda e: abs(e[0] - metre))[1]
assert not braked(drive(straight, 125, 3)), 'no brake on a straight'
for side in (1, -1):
    for level, low, high in ((1, 75, 98), (2, 65, 88), (3, 50, 74)):
        log = drive(bend(24, 38, side), 115, level); on = braked(log)
        assert on and 185 < on[0][0] < 250, ('brakes before the corner', level, on[:1])
        assert low < at(log, 262) < high, ('speed in the corner', level, at(log, 262))
    assert at(drive(bend(24, 38, side), 115, 1), 262) > at(drive(bend(24, 38, side), 115, 2), 262) > at(drive(bend(24, 38, side), 115, 3), 262), 'the levels differ'
    assert not braked(drive(straight, 100, wide=.12 * side)) and braked(drive(straight, 100, wide=.4 * side)), 'the car runs off the line'
assert not braked(drive(bend(35), 115, 0)), 'off is off'
assert not braked(drive(bend(35), 48, gas=0)), 'slow enough already'
assert not braked(drive(bend(250, 150), 120, 3)), 'a wide bend goes with full gas'
assert not braked(drive(road((250, 0), (7, 60), (7, -60), (300, 0)), 115)), 'a kink in the line is no corner'
assert not braked(drive(bend(35), 115, 3, height=2.5)), 'no brake in the air'
for level in (1, 2, 3, 4):
    for height in (-10., -4.01, 4.01, float('nan')):
        assert not braked(drive(bend(35), 115, level, height=height)), ('reject other decks', level, height)
    assert not braked(drive(bend(35), 115, level, slide=.7)), ('no assist in a drift', level)
    assert not braked(drive(straight, 125, level)), ('straight with no corner', level)
for side in (1, -1):
    release = braked(drive(bend(24, 38, side), 115, 4))
    normal = braked(drive(bend(24, 38, side), 115, 2))
    assert release and max(e[2] for e in release) < .0011, 'release mode never brakes'
    assert release[0][0] < normal[0][0], 'release starts earlier than normal braking'
    wide_release = braked(drive(straight, 100, 4, wide=.4 * side))
    assert wide_release and max(e[2] for e in wide_release) < .0011, 'running wide only releases gas'
fixture = (F * 2 * 20)(*[(F * 2)(k * 3.6, 0) for k in range(20)])
for level, height, slide in ((0, 0, 0), (5, 0, 0), (4, -10, 0), (2, 3, 0), (4, 0, 1), (2, 0, 1)):
    assert dll.interrupt(fixture, level, F(height), F(slide)) == 0, ('active help stops immediately', level, height, slide)
assert not braked(drive(bend(35), 115, 3, slide=.7)), 'a drift is not braked'
near = [e for e in drive(bend(35), 100, 3, steer=.9) if e[0] < 225 and e[2] > 0]
assert near and max(e[2] for e in near) < .01, 'with the wheel turned only the gas goes for a corner ahead'
assert not braked(drive(bend(35), 115, 3, backwards=True)), 'not on the way back'
assert not braked(drive(straight, 115, 3, broken=True)), 'an old point at the end of the line is no corner'
runs = sum(1 for a, b in zip(drive(bend(35), 115), drive(bend(35), 115)[1:]) if a[2] == 0 and b[2] > 0)
assert runs <= 3, ('one corner is braked in a few pushes', runs)
print('brake help: legacy strengths, release-only mode and earlier onset, both decks, immediate drift/invalid-state rejection, straight, corners, wide, kink, air, wrong way, broken line, own brake passed')
