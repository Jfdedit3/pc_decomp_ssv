"""Compile and execute C lowered from actual x86 bytes; no game execution."""
import glob
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from lift_game import CheckedLifter
from tools.disasm.disasm32 import Instruction
from capstone import Cs, CS_ARCH_X86, CS_MODE_32


def compiler():
    found = shutil.which('clang') or shutil.which('gcc')
    env = os.environ.copy()
    if found:
        return [found], env
    ndks = sorted(glob.glob(str(Path.home() / 'AppData/Local/Android/Sdk/ndk/*/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe')))
    if not ndks:
        raise RuntimeError('Host clang/gcc not found')
    vc = sorted(glob.glob('C:/Program Files (x86)/Microsoft Visual Studio/*/BuildTools/VC/Tools/MSVC/*'))[-1]
    sdk = Path('C:/Program Files (x86)/Windows Kits/10')
    version = sorted((sdk / 'Include').iterdir())[-1].name
    includes = [Path(vc)/'include', sdk/'Include'/version/'ucrt', sdk/'Include'/version/'shared', sdk/'Include'/version/'um']
    libs = [Path(vc)/'lib/x64', sdk/'Lib'/version/'ucrt/x64', sdk/'Lib'/version/'um/x64']
    env['INCLUDE'] = ';'.join(map(str, includes))
    env['LIB'] = ';'.join(map(str, libs))
    env['P2B_LINK'] = str(Path(vc)/'bin/Hostx64/x64/link.exe')
    return [ndks[-1], '--target=x86_64-pc-windows-msvc'], env


def runtime_helpers():
    # Exercise the project's real conversion, tag, and stack helpers, without
    # importing its ARM64-only guest memory mapping into the host test process.
    def extract(path, names):
        text = path.read_text(encoding='utf-8')
        result = []
        for name in names:
            match = re.search(r'\bstatic\s+inline\b[^;{}]*\b' + re.escape(name) + r'\s*\([^;{}]*\)\s*\{', text)
            if not match:
                raise ValueError(f'production helper not found: {name} in {path}')
            pos = match.start()
            end = match.end()
            depth = 1
            while depth:
                depth += (text[end] == '{') - (text[end] == '}')
                end += 1
            helper = text[pos:end]
            if name in ('lift32_read', 'lift32_write'):
                helper = helper.replace('uintptr_t memory', 'void *memory')
            result.append(helper)
        return result

    host = ROOT / 'android/host'
    types = extract(host / 'recomp_types.h', (
        'fp_push_local_impl', 'fp_pop_local_impl', 'fp_push_impl', 'fp_pop_impl',
        'fp_round_cw', 'fp_st0_to_i64', 'fp_cw_masks'))
    math = extract(host / 'instruction_math.h', (
        'lift32_read', 'lift32_write', 'lift32_divide', 'lift32_signed', 'lift32_imul', 'lift32_fist_detail',
        'lift32_top', 'lift32_status', 'lift32_clear_c1', 'lift32_occupy', 'lift32_shadow_sign',
        'lift32_fist_status', 'lift32_fninit'))
    return '\n'.join(types + math)


PREAMBLE = r'''
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
static uint8_t memory[4096];
static void void_lift_trap(uint32_t address, const char *instruction) { (void)address; (void)instruction; abort(); }
#define MEM8(a) (*(uint8_t*)(memory+(uint32_t)(a)))
#define MEM16(a) (*(uint16_t*)(memory+(uint32_t)(a)))
#define MEM32(a) (*(uint32_t*)(memory+(uint32_t)(a)))
#define MEM64(a) (*(uint64_t*)(memory+(uint32_t)(a)))
#define ADDR(a) (memory+(uint32_t)(a))
#define FPU_CMP(x,y) ((x)<(y)?-1:(x)>(y)?1:(x)==(y)?0:2)
#define SET_LO16(r,v) ((r)=((r)&0xFFFF0000u)|(uint16_t)(v))
static double _st[8];
static int64_t g_st_i64[8];
static int _fp_top, _fpu_cmp;
static uint16_t _fpu_cw;
uint16_t g_fpu_sw,g_fpu_tw,g_fpu_cs,g_fpu_ds,g_fpu_opcode;
uint32_t g_fpu_ip,g_fpu_op;
unsigned g_fpu_top_bias;
static uint64_t g_fp_round_mask,g_fp_store_mask;
#define g_fpu_cw _fpu_cw
#define g_fp_top _fp_top
#define g_st _st
#define void_fpu_cmp _fpu_cmp
static inline void lift32_clear_c1(void);
#define fp_occupy(i) lift32_occupy(&g_fpu_tw, &_fp_top, &g_fpu_top_bias, (i))
static uint32_t eax,ebx,ecx,edx,esp,ebp,esi,edi,_flag_a,_flag_b,_cf,_flag_k;
static uint64_t _mm[8];
typedef union { uint8_t u8[16]; uint16_t u16[8]; int16_t i16[8]; uint32_t u32[4]; uint64_t u64[2]; } xmm_t;
static xmm_t _xmm[8];
static xmm_t xmm_ld(uint32_t a) { xmm_t x; memcpy(&x,memory+a,16);return x; }
#define FK_EFLAGS 0
#define CC_B 1
#define CC_AE 2
#define CC_E 3
#define CC_NE 4
#define CC_BE 5
#define CC_A 6
static int recomp_cond(unsigned k,unsigned a,unsigned b,unsigned cc) {
 (void)k;(void)b; switch(cc) {case CC_B:return a&1;case CC_AE:return !(a&1);
 case CC_E:return !!(a&64);case CC_NE:return !(a&64);case CC_BE:return !!(a&65);case CC_A:return !(a&65);}return 0;
}
'''


def main():
    from types import SimpleNamespace
    from catalog_entry_quality import bogus_reason
    def fake_function(mnemonic):
        i = SimpleNamespace(address=0x1000, end_address=0x1001, mnemonic=mnemonic)
        return SimpleNamespace(address=0x1000, blocks={0x1000: SimpleNamespace(instructions=[i])})
    assert bogus_reason(fake_function('int3'), lambda a,n: b'\xc3') is None
    assert bogus_reason(fake_function('int3'), lambda a,n: b'\xcc')
    assert bogus_reason(fake_function('cli'))
    assert bogus_reason(fake_function('paddq')) is None
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    cases = []

    def case(name, code, before, after):
        lifter = CheckedLifter()
        lifter._flag_state = ('eflags', '_flag_a, _flag_b')
        lines = []
        for i in md.disasm(bytes.fromhex(code), 0x401000):
            insn = Instruction(i.address, i.size, i.mnemonic, i.op_str, bytes(i.bytes), list(i.operands))
            lines.extend(lifter.lift_instruction(insn))
        assert lines and not any('void_lift_trap' in line or 'unknown condition' in line for line in lines), (name, lines)
        cases.append(('static int test_%d(void) { memset(memory,0,sizeof memory); memset(_st,0,sizeof _st); memset(g_st_i64,0,sizeof g_st_i64); _fp_top=1; _fpu_cw=0x37F; g_fpu_top_bias=0; g_fpu_sw=0; g_fpu_tw=0xFFFF; g_fp_round_mask=~0ull; g_fp_store_mask=~0ull; esp=256; ebx=256; eax=0;\n' % len(cases))
                     + before + '\nseed_x87_tags();\n' + '\n'.join(lines) + '\nif (!(' + after + ')) { puts("FAIL ' + name + '"); return 1; } return 0; }')

    for bits, code in ((16,'df0b'),(32,'db0b'),(64,'dd0b')):
        for val, want in (('3.9','3'),('-3.9','-3'),('NAN',('INT64_MIN' if bits == 64 else str(-(1 << (bits-1))))),('INFINITY',('INT64_MIN' if bits == 64 else str(-(1 << (bits-1)))))):
            case(f'fisttp{bits} {val}',code,f'_st[0]={val}; _fpu_cw=0xB7F;',f'(int{bits}_t)MEM{bits}(256)=={want} && _fp_top==0 && _fpu_cw==0xB7F')
    for code, bits, pop in (('de13',16,0),('de1b',16,1),('da13',32,0),('da1b',32,1)):
        for value,want in (('-3.0',-1),('-2.0',0),('4.0',1),('NAN',2)):
            case('ficom flags',code,f'_st[0]={value}; MEM{bits}(256)=(uint{bits}_t)-2; _flag_a=0x845; _cf=1;',f'_fpu_cmp=={want} && _fp_top=={1-pop} && _flag_a==0x845 && _cf==1')
    case('paddq mm wrap','0fd4c1','_mm[0]=UINT64_MAX; _mm[1]=2;','_mm[0]==1')
    case('psubq mm wrap','0ffbc1','_mm[0]=0; _mm[1]=2;','_mm[0]==UINT64_MAX-1')
    case('pmuludq mm unsigned','0ff4c1','_mm[0]=UINT64_C(0x87654321FFFFFFFF); _mm[1]=UINT64_C(0x12345678FFFFFFFF);','_mm[0]==UINT64_C(0xFFFFFFFE00000001)')
    case('paddq xmm lanes','660fd4c1','_xmm[0].u64[0]=UINT64_MAX; _xmm[0].u64[1]=4; _xmm[1].u64[0]=2; _xmm[1].u64[1]=7;','_xmm[0].u64[0]==1 && _xmm[0].u64[1]==11')
    case('pmuludq xmm lanes','660ff4c1','_xmm[0].u32[0]=0xFFFFFFFF; _xmm[0].u32[2]=3; _xmm[1].u32[0]=2; _xmm[1].u32[2]=7;','_xmm[0].u64[0]==UINT64_C(0x1FFFFFFFE) && _xmm[0].u64[1]==21')
    case('paddq memory','0fd403','_mm[0]=UINT64_MAX; MEM64(256)=2;','_mm[0]==1')
    case('pmuludq memory','0ff403','_mm[0]=0xFFFFFFFF; MEM64(256)=2;','_mm[0]==UINT64_C(0x1FFFFFFFE)')
    case('pextrw','0fc5c103','_mm[1]=UINT64_C(0xFEDC123456789ABC);','eax==0xFEDC')
    case('pinsrw','0fc4c003','_mm[0]=UINT64_C(0x1111222233334444); eax=0xFEDC;','_mm[0]==UINT64_C(0xFEDC222233334444)')
    case('pshufw','0f70c11b','_mm[1]=UINT64_C(0x1111222233334444);','_mm[0]==UINT64_C(0x4444333322221111)')
    case('pshufw alias','0f70c01b','_mm[0]=UINT64_C(0x1111222233334444);','_mm[0]==UINT64_C(0x4444333322221111)')
    case('pmulhuw mm','0fe4c1','_mm[0]=_mm[1]=UINT64_MAX;','_mm[0]==UINT64_C(0xFFFEFFFEFFFEFFFE)')
    case('pmulhuw xmm','660fe4c1','_xmm[0].u64[0]=_xmm[0].u64[1]=_xmm[1].u64[0]=_xmm[1].u64[1]=UINT64_MAX;','_xmm[0].u64[0]==UINT64_C(0xFFFEFFFEFFFEFFFE) && _xmm[0].u64[1]==UINT64_C(0xFFFEFFFEFFFEFFFE)')
    for code in ('d933','66d933'):
        short=code.startswith('66');sw,tw,ip=(2,4,6) if short else (4,8,12)
        case('fnstenv layout'+str(short),code,'_fp_top=2; _st[0]=0; _st[1]=1; _fpu_cmp=-1; _fpu_cw=0x340; g_fpu_sw=0; g_fpu_ip=0x1234; g_fpu_op=0x5678; g_fpu_cs=3; g_fpu_ds=4; g_fpu_opcode=0x321;',f'MEM16(256)==0x340 && MEM16(256+{sw})==0x3100 && MEM16(256+{tw})==0x1FFF && MEM16(256+{ip})==0x1234 && _fpu_cw==0x37F && _fp_top==2 && _st[1]==1')
        fld='66d923' if short else 'd923'
        case('fldenv TOP'+str(short),fld,f'_fp_top=2; _st[0]=5; _st[1]=7; MEM16(256)=0xB7F; MEM16(256+{sw})=0x7D00; MEM16(256+{tw})=0x3FFF;', '_fp_top==1 && _fpu_cw==0xB7F && _st[0]==7 && (_fpu_cmp & 0x4700)==0x4500')
    case('fninit','dbe3','_fp_top=3; _fpu_cw=0; _fpu_cmp=-1;','_fp_top==0 && _fpu_cw==0x37F && _fpu_cmp==1 && g_fpu_tw==0xFFFF')
    # All eight FCMOV conditions: true and false, exact integer shadow copied.
    for byte,flags in (('c1',1),('c9',64),('d1',1),('d9',4)):
        for op,flag in (('da',flags),('db',0)):
            case('fcmov '+op+byte,op+byte,f'_st[0]=2; _st[1]=9; g_st_i64[1]=9; _flag_a={flag};', '_st[0]==9 && g_st_i64[0]==9 && _fp_top==1')
    for byte,flags in (('c1',1),('c9',64),('d1',1),('d9',4)):
        for op,flag in (('da',0),('db',flags)):
            case('fcmov false '+op+byte,op+byte,f'_st[0]=2; _st[1]=9; g_st_i64[0]=2; _flag_a={flag};', '_st[0]==2 && g_st_i64[0]==2 && _fp_top==1')
    case('fstpnce','d9d9','_st[0]=4; _st[1]=9; _fp_top=2;','_st[0]==4 && _fp_top==1')
    for code in ('dbe1','dbe0','dbe4'):
        case('obsolete compatibility '+code,code,'_st[0]=4;','_st[0]==4 && _fp_top==1')
    case('fnstenv displacement contains 66','d9b366000000','_fpu_cmp=1; _fp_top=0; _fpu_cw=0x37F;', 'MEM16(256+0x66+8)==0xFFFF && MEM16(256+0x66+2)==0xFFFF')
    case('environment round trip','d933d923','_fp_top=2; _st[0]=1.25; _st[1]=-7; _fpu_cmp=2; _fpu_cw=0xB40;', '_st[0]==1.25 && _st[1]==-7 && _fp_top==2 && _fpu_cw==0xB40 && (_fpu_cmp & 0x4700)==0x4500')
    case('fisttp exact shadow','dd0b','_st[0]=(double)INT64_MAX; g_st_i64[0]=INT64_MAX;', '(int64_t)MEM64(256)==INT64_MAX && _fp_top==0')
    case('fbstp integer indefinite','df33','_st[0]=NAN;', 'MEM8(263)==0xC0 && MEM8(264)==0xFF && MEM8(265)==0xFF && _fp_top==0')
    case('fbstp rounding','df33','_st[0]=1.9; _fpu_cw=0xB7F;', 'MEM8(256)==2 && MEM8(265)==0 && _fp_top==0')
    case('ficomp status word','da1bdfe0','_st[0]=-3; MEM32(256)=(uint32_t)-2; _cf=1; _flag_a=0x845;', '(eax & 0xFFFF)==0x100 && _fp_top==0 && _flag_a==0x845 && _cf==1')
    case('fbstp','df33','_st[0]=-123456789012345.0;', 'MEM8(256)==0x45 && MEM8(257)==0x23 && MEM8(263)==1 && MEM8(265)==0x80 && _fp_top==0')
    case('fbld','df23','MEM8(256)=0x45; MEM8(257)=0x23; MEM8(258)=1; MEM8(265)=0x80;','_st[0]==-12345 && g_st_i64[0]==-12345 && _fp_top==2')
    helpers = runtime_helpers() + '\n#define fp_pop() fp_pop_impl(_st,&_fp_top)\n#define fp_push(v) fp_push_impl(_st,&_fp_top,v)\nstatic void fp_push_i64(int64_t v) { fp_push((double)v); g_st_i64[0]=v; }\nstatic void seed_x87_tags(void) { g_fpu_tw=0xFFFF; for (int i=0;i<_fp_top && i<8;i++) { unsigned p=(g_fpu_top_bias-(unsigned)_fp_top+(unsigned)i)&7; g_fpu_tw &= (uint16_t)~(3u << (2*p)); } }\n'
    source=PREAMBLE+helpers+'\n'.join(cases)+'\nint main(void) { int r=0;'+''.join(f'r |= test_{i}();' for i in range(len(cases)))+f'if(!r) puts("{len(cases)} lifted instruction execution cases passed"); return r; }}'
    scratch=ROOT/'.relay-scratch/p2b/op-tests';scratch.mkdir(parents=True,exist_ok=True)
    c=scratch/'ops.c';c.write_text(source)
    cc,env=compiler()
    for opt in ('-O0','-O2'):
        exe=scratch/('ops'+opt[1:]+('.exe' if os.name=='nt' else ''))
        command=cc+['-std=c11',opt,str(c),'-o',str(exe)]
        if 'P2B_LINK' in env:
            obj=exe.with_suffix('.obj')
            command=cc+['-std=c11',opt,'-c',str(c),'-o',str(obj)]
        if os.name!='nt':command+=['-lm']
        subprocess.run(command,env=env,check=True,timeout=60,capture_output=True,text=True)
        if 'P2B_LINK' in env:
            subprocess.run([env['P2B_LINK'], '/nologo', str(obj), '/out:'+str(exe), '/subsystem:console', 'libcmt.lib', 'libvcruntime.lib', 'libucrt.lib', 'kernel32.lib'], env=env,check=True,timeout=60,capture_output=True,text=True)
        subprocess.run([str(exe)],check=True,timeout=30)
    print('Host compile/run passed at O0 and O2')


if __name__=='__main__':
    try: main()
    except subprocess.CalledProcessError as e:
        print(e.stdout or '',e.stderr or '',file=sys.stderr)
        raise


