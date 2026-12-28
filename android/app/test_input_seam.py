"""Run the production C mapping/merge helpers as a Windows DLL (NDK clang + SDK UCRT)."""
import ctypes
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
OUT = Path(os.environ.get('SS_TEST_OUT_DIR', str(ROOT / '.relay-scratch/p6/unit')))
OUT.mkdir(parents=True, exist_ok=True)
sdk = Path(os.environ.get('ANDROID_SDK_ROOT', Path.home() / 'AppData/Local/Android/Sdk'))
bin_dir = sdk / 'ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
ucrt = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10/Lib'
ucrt = sorted(ucrt.glob('*/ucrt/x64/ucrt.lib'))[-1]
# Minimal ABI declarations permit building host helpers without a Visual Studio installation.
(OUT / 'stdint.h').write_text('typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t; typedef short int16_t; typedef int int32_t;\n')
(OUT / 'string.h').write_text('typedef unsigned long long size_t; void *memset(void *,int,size_t); void *memcpy(void *,const void *,size_t);\n')
(OUT / 'math.h').write_text('float fmaxf(float,float); float fminf(float,float); float fabsf(float); long lrintf(float); long lrint(double); double atan2(double,double);\n')
(OUT / 'test.c').write_text(r'''
#include "splitsecond_pad.h"
int _fltused;
void *memset(void *p,int c,size_t n) { unsigned char *b=p; for(size_t i=0;i<n;++i)b[i]=(unsigned char)c; return p; }
void *memcpy(void *p,const void *q,size_t n) { unsigned char *b=p; const unsigned char *a=q; for(size_t i=0;i<n;++i)b[i]=a[i]; return p; }
float fabsf(float f) { return f<0?-f:f; }
__declspec(dllexport) int test_all(void) {
    ss_pad_source a={0}, b={0}; unsigned char out[272]; int32_t v;
    ss_pad_dijoystate(a,out);
    memcpy(&v,out+32,4); if(v!=-1 || out[48]) return 1;
    a.lx=-1; a.rt=1; a.buttons=0x1000; b.lx=.5f; b.lt=.25f; b.buttons=0x2000;
    ss_pad_source m=ss_pad_merge(a,b);
    if(m.lx!=-1 || m.lt!=.25f || m.rt!=1 || m.buttons!=0x3000) return 2;
    ss_pad_dijoystate(m,out); memcpy(&v,out,4); if(v!=-32767) return 3;
    memcpy(&v,out+8,4); if(v!=-24575) return 4;
    if(out[48]!=128 || out[49]!=128 || out[50]) return 5;
    const uint16_t buttons[10]={0x1000,0x2000,0x4000,0x8000,0x100,0x200,0x20,0x10,0x40,0x80};
    for (int i=0;i<10;++i) {
        a=(ss_pad_source){0}; a.buttons=buttons[i]; ss_pad_dijoystate(a,out);
        for (int j=0;j<10;++j) if (out[48+j]!=(i==j?128:0)) return 20+i;
    }
    a=(ss_pad_source){0}; b=(ss_pad_source){0}; b.lx=1; b.ry=1; b.buttons=0x8010;
    ss_pad_dijoystate(ss_pad_merge(a,b),out);
    memcpy(&v,out,4); if(v!=32767) return 6;
    memcpy(&v,out+16,4); if(v!=32767 || out[51]!=128 || out[55]!=128) return 7;
    const uint16_t hats[8]={1,9,8,10,2,6,4,5};
    for(int i=0;i<8;i++) { a.buttons=hats[i]; ss_pad_dijoystate(a,out); memcpy(&v,out+32,4); if(v!=i*4500) return 8+i; }
    a=(ss_pad_source){0}; a.lt=a.rt=1; ss_pad_dijoystate(a,out); memcpy(&v,out+8,4); if(v) return 16;
    a.lx=2; a.ry=-2; ss_pad_dijoystate(a,out); memcpy(&v,out,4); if(v!=32767) return 17;
    memcpy(&v,out+16,4); if(v!=-32767) return 18;
    return 0;
}
''')
subprocess.run([str(bin_dir/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-c', '-O0', '-fno-builtin', '-nostdinc', '-I'+str(OUT), '-I'+str(ROOT/'android/host'), str(OUT/'test.c'), '-o', str(OUT/'test.obj')], check=True)
subprocess.run([str(bin_dir/'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib', '/out:'+str(OUT/'test.dll'), str(OUT/'test.obj'), str(ucrt)], check=True)
result = ctypes.CDLL(str(OUT/'test.dll')).test_all()
assert result == 0, f'C mapping assertion {result} failed'
print('input seam: production C merge, axes, triggers, face buttons, camera, pause, neutral and 8 POV sectors passed')
