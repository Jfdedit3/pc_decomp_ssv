"""Differential test for all configured x87-local functions."""
import glob
import argparse
import json
import os
import re
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
out = root / '.relay-scratch/g37/runD/harness'
out.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(root / 'tools'))
from lift_game import analyze_pe, build_iat_map, BoundedDisassembler, CheckedLifter, lift_function_linear, complete_eh_owner
from x87_locals_lower import lower
from x87_locals_analysis import ARITH_MEMORY
from x87_call_summary import summarize_calls
from capstone.x86 import X86_OP_MEM

parser = argparse.ArgumentParser()
parser.add_argument('--json-summary', action='store_true')
parser.add_argument('--config', type=Path, default=root / 'config/x87-locals.json')
args = parser.parse_args()

module_files = {'splitsecond': 'SplitSecond.port.exe', 'fmodex': 'fmodex.dll',
                'fmod_event': 'fmod_event.dll', 'binkw32': 'binkw32.dll'}
modules = {}
items = json.loads(args.config.read_text(encoding='utf-8'))['functions']
if len(items) < 5 or len({(x['module'], x['va']) for x in items}) != len(items):
    raise SystemExit('FAIL: whitelist requires at least five distinct functions')
controls, locals_, pairs = [], [], []
float_returns, float_return_sites, tls_sites = set(), set(), set()
return_depths, call_sites, guarded_sites, trap_sites, switch_data = {}, [], [], [], []
with_arith = with_calls = 0
for item in items:
    module = item['module']
    if module not in module_files:
        raise SystemExit('FAIL: unknown module ' + module)
    if module not in modules:
        path = root / 'generated/input' / module_files[module]
        info = analyze_pe(str(path)); imports = build_iat_map(info)
        decoder = BoundedDisassembler(path.read_bytes(), info.image_base, info.sections)
        entries = {int(x, 0) for x in json.loads((root / 'generated'/module/'report.json').read_text())['dispatch_entries']}
        modules[module] = decoder, imports, entries
    decoder, imports, entries = modules[module]
    address = int(item['va'], 0)
    function = decoder.disassemble_function(address, imports)
    complete_eh_owner(decoder, function, imports)
    insns = sorted({i.address: i for b in function.blocks.values() for i in b.instructions}.values(), key=lambda i: i.address)
    name = f'{address:08X}'
    control = lift_function_linear(CheckedLifter(iat_map=imports, lifted=entries, precise_sbb=True, precise_carry=True),
                                   'control_' + name, insns, set(function.blocks), function.address,
                                   indirect_targets=function.jump_targets)
    summaries = summarize_calls(function, decoder, imports, entries)
    float_returns.update(target for target, effect in summaries.items() if effect == 1 and isinstance(target, int))
    float_return_sites.update(key[1] for key, effect in summaries.items() if effect == 1 and isinstance(key, tuple))
    tls_sites.update(key[1] for key, effect in summaries.items() if isinstance(key, tuple) and getattr(effect, 'import_name', '') == 'kernel32.dll!TlsGetValue')
    local, proof = lower(function, control, other_entries=entries, call_summaries=summaries)
    return_depths[name] = next(iter(proof.returns))
    for ins in insns:
        if ins.is_call:
            call_sites.append((name, ins.address, proof.before[ins.address]))
        if ins.mnemonic.lower() == 'int3':
            trap_sites.append((name, ins.address, proof.before[ins.address]))
    switch_addresses = sorted(getattr(function, '_x87_switch_targets', {}))
    if switch_addresses:
        tail_site = switch_addresses[0]
        call_sites.append((name, tail_site, proof.before[tail_site]))
        for ins in insns:
            if ins.address not in switch_addresses:
                continue
            memory = next((o.mem for o in ins.operands if o.type == X86_OP_MEM), None)
            if memory is None or memory.base or not memory.index or memory.scale != 4:
                raise SystemExit(f'FAIL: unsupported switch table operand {name}:{ins.address:08X}')
            base = memory.disp & 0xffffffff
            raw = decoder.read_bytes(base, 256)
            if len(raw) != 256:
                raise SystemExit(f'FAIL: cannot read switch table {base:08X}')
            switch_data.append((name, base, raw))
    guarded_sites.extend((name, int(site, 16)) for site in re.findall(r'x87_locals_fail\(0x([0-9A-Fa-f]{8})u\)', local))
    def instrument_calls(body):
        pattern = r'(?m)^([^\n]*\bRECOMP_I?CALL\([^\n]*?/\* 0x([0-9A-Fa-f]{8}): call\b[^\n]*\n)'
        result, count = re.subn(pattern, lambda m: f'    HARNESS_CALL_SITE(0x{m[2]}u);\n' + m[1], body)
        if count != sum(ins.is_call for ins in insns):
            raise SystemExit(f'FAIL: could not instrument every call in {name}')
        if switch_addresses:
            if result.count('RECOMP_ITAIL(_itail_tgt);') != 1:
                raise SystemExit(f'FAIL: could not instrument switch tail in {name}')
            result = result.replace('RECOMP_ITAIL(_itail_tgt);', f'HARNESS_CALL_SITE(0x{tail_site:08X}u); RECOMP_ITAIL(_itail_tgt);')
        edge_pattern = r'(?m)^([^\n]*RECOMP_BACKEDGE\(\);[^\n]*\n)([^\n]*?/\* 0x([0-9A-Fa-f]{8}):[^\n]*\n)'
        result = re.sub(edge_pattern, lambda m: f'    HARNESS_BACKEDGE_SITE(0x{m[3]}u);\n' + m[1] + m[2], result)
        return result
    with_arith += any(ins.mnemonic.lower() in ARITH_MEMORY for ins in insns)
    with_calls += any(ins.is_call for ins in insns)
    controls.append(instrument_calls(control))
    locals_.append(instrument_calls(local.replace('void control_' + name, 'void local_' + name, 1)))
    pairs.append(name)

types = (root / 'android/host/recomp_types.h').read_text(encoding='utf-8')
runtime = (root / 'android/host/instruction_math.h').read_text(encoding='utf-8')
window = types[types.index('static __attribute__((noinline, cold)) void fp_window_recentre'):types.index('\n#else\n#define fp_push', types.index('static __attribute__((noinline, cold)) void fp_window_recentre'))]
clear = runtime[runtime.index('static inline void lift32_clear_c1(void) {'):runtime.index('\nstatic inline void lift32_occupy')]
header = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>
#define RECOMP_X87_SLOTS 256
extern unsigned char mem[65552];
extern uint32_t regs[8], flags[4];
extern double window[256]; extern int64_t shadow[256];
extern int g_fp_sp, g_fp_top, void_fpu_cmp;
extern unsigned g_fpu_top_bias;
extern uint32_t fs_base;
extern uint16_t g_fpu_tw, g_fpu_sw, g_fpu_cw;
#define g_st_win window
#define g_st_i64_win shadow
#define g_st (*(double (*)[8])(window+g_fp_sp))
#define _st g_st
#define _fpu_cmp void_fpu_cmp
#define _fpu_cw g_fpu_cw
#define _fp_top g_fp_top
typedef union { float f32[4]; double f64[2]; uint64_t u64[2]; uint32_t u32[4]; int32_t i32[4]; uint16_t u16[8]; int16_t i16[8]; uint8_t u8[16]; } xmm_t;
extern xmm_t _xmm[8]; extern unsigned edge_count, active_iter; extern uint32_t harness_edge_site; extern const char *active_name;
extern unsigned harness_tail_taken, harness_tail_depth, current_depth;
#define HARNESS_BACKEDGE_SITE(va) (harness_edge_site=(va))
#define RECOMP_BACKEDGE() do { if (++edge_count > 10000) { fprintf(stderr,"backedge limit %s iteration %u site=%08x esp=%08x eax=%08x edx=%08x count=%08x\n",active_name,active_iter,harness_edge_site,esp,eax,edx,MEM32(esp+0x2b0)); abort(); } } while(0)
static inline float sse_f32(uint32_t u) { float f; memcpy(&f,&u,4); return f; }
#define SSE_COMI(a,b) ((a)<(b)?0x01u:(a)>(b)?0x00u:(a)==(b)?0x40u:0x45u)
#define g_st_i64 (*(int64_t (*)[8])(shadow+g_fp_sp))
#define X87_GPUSH(s,i) do { fp_push(s); g_st_i64[0] = (i); } while (0)
#define X87_GPOP(s,i) do { (i) = g_st_i64[0]; (s) = fp_pop(); } while (0)
#define eax regs[0]
#define ebx regs[1]
#define ecx regs[2]
#define edx regs[3]
#define esp regs[4]
#define ebp regs[5]
#define esi regs[6]
#define edi regs[7]
#define ADDR(a) (mem+((uint32_t)(a)&65535u))
#define FS_BASE fs_base
static inline xmm_t xmm_ld(uint32_t a) { xmm_t v; memcpy(&v,ADDR(a),16); return v; }
static inline void xmm_st(uint32_t a, xmm_t v) { memcpy(ADDR(a),&v,16); }
#define MEM8(a) (*(uint8_t*)ADDR(a))
#define MEM16(a) (*(uint16_t*)ADDR(a))
#define MEM32(a) (*(uint32_t*)ADDR(a))
#define MEM64(a) (*(uint64_t*)ADDR(a))
#define LO8(a) ((uint8_t)(a))
#define LO16(a) ((uint16_t)(a))
#define HI8(a) ((uint8_t)((a)>>8))
#define SET_LO8(a,v) ((a)=((a)&0xffffff00u)|(uint8_t)(v))
#define SET_LO16(a,v) ((a)=((a)&0xffff0000u)|(uint16_t)(v))
#define SET_HI8(a,v) ((a)=((a)&0xffff00ffu)|((uint32_t)(uint8_t)(v)<<8))
#define __rdtsc() (UINT64_C(0x3141592600000000) + (uint64_t)active_iter * 17u + edge_count)
#define __rdtsc() (UINT64_C(0x3141592600000000) + (uint64_t)active_iter * 17u + edge_count)
#define PUSH32(s,v) do { uint32_t q_=(v); (s)-=4; MEM32(s)=q_; } while(0)
#define POP32_VAL(s) ((s)+=4,MEM32((s)-4))
#define RECOMP_REGS_LOCALS
#define RECOMP_REGS_OUT() ((void)0)
#define RECOMP_ENTER(x) ((void)0)
#define RECOMP_FLAGS_OUT() (flags[0]=_flag_k,flags[1]=_flag_a,flags[2]=_flag_b,flags[3]=_cf)
#define RECOMP_FLAGS_IN() (_flag_k=flags[0],_flag_a=flags[1],_flag_b=flags[2],_cf=flags[3])
void harness_call(const char *);
void harness_icall(uint32_t);
void harness_itail(uint32_t);
void void_lift_trap(uint32_t,const char *);
void harness_call_site(uint32_t);
void harness_mark(uint32_t);
#define HARNESS_CALL_SITE(va) harness_call_site(va)
#define X87_LOCALS_TEST_HOOK(va) harness_mark(va)
#define RECOMP_CALL(fn) do { PUSH32(esp,0xDEAD0000u); RECOMP_FLAGS_OUT(); harness_call(#fn); } while(0)
#define RECOMP_ICALL(target) do { uint32_t t_=(target); PUSH32(esp,0xDEAD0000u); RECOMP_FLAGS_OUT(); harness_icall(t_); } while(0)
#define RECOMP_ITAIL(target) do { uint32_t t_=(target); harness_tail_taken=1;harness_tail_depth=current_depth;if(t_!=0xDEAD0000u){RECOMP_FLAGS_OUT(); harness_itail(t_);} } while(0)
'''
flag_macros = types[types.index('#define CMP_EQ'):types.index('\n/*\n * A rotate')]
status_helpers = runtime[runtime.index('static inline unsigned lift32_top(void)'):runtime.index('\nstatic inline void lift32_fnclex')]
write_helper = runtime[runtime.index('static inline void lift32_write('):runtime.index('\n/* No signed dividend')].replace('lift32_write(', 'harness_lift32_write(', 1)
write_helper += '\n#define lift32_write(p,v,n) harness_lift32_write((uintptr_t)(p),(v),(n))\n'
fist_detail = runtime[runtime.index('static inline uint64_t lift32_fist_detail('):runtime.index('\n#ifndef VOID_CPU_PER_THREAD', runtime.index('static inline uint64_t lift32_fist_detail('))]
fist_status = runtime[runtime.index('static inline uint64_t lift32_fist_status('):runtime.index('\nstatic inline void lift32_fninit', runtime.index('static inline uint64_t lift32_fist_status('))]
shadow_sign = runtime[runtime.index('static inline void lift32_shadow_sign('):runtime.index('\nstatic inline uint64_t lift32_fist_status')]
occupy = runtime[runtime.index('static inline void lift32_occupy('):runtime.index('\nstatic inline void lift32_shadow_sign')]
push_i64 = types[types.index('#define fp_push_i64(v)'):types.index('\n/* fxch', types.index('#define fp_push_i64(v)'))]
exchange = types[types.index('#define fp_xch(i)'):types.index('\n\n/* fist/fistp', types.index('#define fp_xch(i)'))]
sse_cmp = types[types.index('static inline uint32_t sse_cmp_pred'):types.index('\n/* ============================================================\n * FPU Stack Helpers')]
(out / 'probe_shared.h').write_text(header + '\n' + flag_macros + '\n' + sse_cmp + '\n' + write_helper + '\n' + fist_detail + '\n' + status_helpers + '\n' + clear + '\n' + occupy + '\n' + shadow_sign + '\n' + fist_status + '\n' + window + '\n' + push_i64 + '\n' + exchange + '\n', encoding='utf-8')
(out / 'probe_control.c').write_text('#include "probe_shared.h"\n' + '\n'.join(controls), encoding='utf-8')
(out / 'probe_local.c').write_text('#include "probe_shared.h"\n' + '\n'.join(locals_), encoding='utf-8')
main = r'''
#include "probe_shared.h"
unsigned char mem[65552]; uint32_t regs[8], flags[4];
xmm_t _xmm[8]; unsigned edge_count,active_iter; const char *active_name; uint32_t fs_base,harness_edge_site;
double window[256]; int64_t shadow[256]; int g_fp_sp,g_fp_top,void_fpu_cmp;
unsigned g_fpu_top_bias; uint16_t g_fpu_tw,g_fpu_sw,g_fpu_cw;
struct call_event { char name[16]; uint32_t gp[8], args[8], flags[4], site; unsigned depth, logical_top; uint8_t tags[8]; uint16_t status, cw; double slots[8]; int64_t shadows[8]; };
static struct call_event call_log[256]; static unsigned call_count;
/* PAIRS */
/* CALL_SITES */
/* GUARD_SITES */
/* TRAP_SITES */
/* SWITCH_DATA */
static uint32_t current_site, forced_site, failed_site;
unsigned current_depth, harness_tail_taken, harness_tail_depth;
static int expecting_guard;
static jmp_buf guard_env, trap_env;
static uint32_t trap_address;
void harness_call_site(uint32_t site) { current_site=site; for(unsigned i=0;i<call_site_count;i++) if(call_sites[i].va==site && !strcmp(call_sites[i].name,active_name)){current_depth=call_sites[i].depth;return;} fprintf(stderr,"unknown call site %08x\n",site);abort(); }
void harness_mark(uint32_t site) { for(unsigned i=0;i<guard_site_count;i++) if(guard_sites[i].va==site && !strcmp(guard_sites[i].name,active_name)) guard_sites[i].observed=1; }
void x87_locals_fail(uint32_t site) { failed_site=site; if(expecting_guard) longjmp(guard_env,1); fprintf(stderr,"unexpected x87 guard failure %08x\n",site);abort(); }
void void_lift_trap(uint32_t site,const char *reason) { (void)reason; trap_address=site; longjmp(trap_env,1); }
static uint32_t execute(void (*fn)(void)) { trap_address=0;harness_tail_taken=0;harness_tail_depth=0; if(!setjmp(trap_env)) fn(); return trap_address; }
static unsigned trap_depth(uint32_t site) { for(unsigned i=0;i<trap_site_count;i++) if(trap_sites[i].va==site && !strcmp(trap_sites[i].name,active_name)) return trap_sites[i].depth; fprintf(stderr,"unknown trap %08x\n",site);abort(); }
/* FLOAT_TARGETS */
/* TLS_SITES */
void harness_call(const char *name) { if(call_count>=256 || !current_site || current_depth>8) {fprintf(stderr,"invalid stub state %s iter=%u count=%u site=%08x depth=%u\n",active_name,active_iter,call_count,current_site,current_depth);abort();} uint32_t allocation=!strcmp(name,"sub_00756F80")?eax:0; struct call_event *e=&call_log[call_count++]; memset(e,0,sizeof *e); strncpy(e->name,name,sizeof e->name-1); memcpy(e->gp,regs,sizeof regs); memcpy(e->flags,flags,sizeof flags); for(unsigned i=0;i<8;i++) e->args[i]=MEM32(esp+4+4*i); e->site=current_site; e->depth=current_depth; e->logical_top=lift32_top(); e->status=lift32_status()&0x4700u; e->cw=g_fpu_cw; for(unsigned i=0;i<current_depth;i++){e->slots[i]=g_st[i];e->shadows[i]=g_st_i64[i];e->tags[i]=(g_fpu_tw>>(2*((e->logical_top+i)&7)))&3u;} if(!strcmp(name,"sub_00626380")){uint32_t out=MEM32(esp+8);MEM32(out+0x110)=active_iter%4;} if (is_float_stub(name)) { static const uint64_t bits[]={0,UINT64_C(0x8000000000000000),1,UINT64_C(0x7ff0000000000000),UINT64_C(0xfff0000000000000),UINT64_C(0x7ff8000012345678),UINT64_C(0x7ff0000012345678)}; unsigned k=active_iter&7; double v; int64_t s=0; if(k==7){s=INT64_C(9007199254740993);v=(double)s;}else memcpy(&v,&bits[k],8); fp_push(v); g_st_i64[0]=s; } if(forced_site==current_site) fp_push(1.0); if(current_site==0x006E8EE8u || current_site==0x006E8E69u) eax=active_iter%4; if(current_site==0x0065155Au) eax=(active_iter%3==0)?0xffffffffu:0; if(current_site==0x0065255Bu) { eax=(MEM32(esp+4)==0 && (active_iter&4))?1:0xffffffffu; esp+=4; } if(current_site==0x0065157Eu) esp+=4; if(current_site==0x006E9010u || current_site==0x006515BDu) esp+=8; if(current_site==0x006E9036u || current_site==0x006515DDu) esp+=12; current_site=0; esp+=4; if(!strcmp(name,"sub_00660E60")) esp+=4; if(allocation){esp-=allocation;eax=0xDEAD0000u;} }
void harness_icall(uint32_t target) { uint32_t site=current_site; char name[16]; snprintf(name,sizeof name,"i%08x",target); harness_call(name); if(is_tls_site(site)){eax=0x6000;esp+=4;} }
void harness_itail(uint32_t target) { uint32_t old=esp; char name[16]; snprintf(name,sizeof name,"t%08x",target); harness_call(name); esp=old; }
struct state { unsigned char mem[65552]; double win[256]; int64_t shadows[256]; xmm_t xmm[8]; uint32_t regs[8],flags[4]; int sp,top,cmp; unsigned bias,edges; uint16_t tw,sw,cw; unsigned calls; struct call_event log[256]; };
static struct state before, after;
static uint32_t rng=0x5638ae03u;
static uint32_t rnd(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static void save(struct state *s){memcpy(s->mem,mem,sizeof mem);memcpy(s->win,window,sizeof window);memcpy(s->shadows,shadow,sizeof shadow);memcpy(s->xmm,_xmm,sizeof _xmm);memcpy(s->regs,regs,sizeof regs);memcpy(s->flags,flags,sizeof flags);s->sp=g_fp_sp;s->top=g_fp_top;s->cmp=void_fpu_cmp;s->bias=g_fpu_top_bias;s->edges=edge_count;s->tw=g_fpu_tw;s->sw=g_fpu_sw;s->cw=g_fpu_cw;s->calls=call_count;memcpy(s->log,call_log,sizeof call_log);}
static void load(struct state *s){memcpy(mem,s->mem,sizeof mem);memcpy(window,s->win,sizeof window);memcpy(shadow,s->shadows,sizeof shadow);memcpy(_xmm,s->xmm,sizeof _xmm);memcpy(regs,s->regs,sizeof regs);memcpy(flags,s->flags,sizeof flags);g_fp_sp=s->sp;g_fp_top=s->top;void_fpu_cmp=s->cmp;g_fpu_top_bias=s->bias;edge_count=s->edges;g_fpu_tw=s->tw;g_fpu_sw=s->sw;g_fpu_cw=s->cw;call_count=s->calls;memcpy(call_log,s->log,sizeof call_log);}
static unsigned status(void){return void_fpu_cmp>=0x10000 ? void_fpu_cmp&0x4700u : void_fpu_cmp==2 ? 0x4500u : void_fpu_cmp<0 ? 0x100u : void_fpu_cmp==0 ? 0x4000u : 0;}
static int live_equal(const struct state *s,unsigned depth){unsigned top=lift32_top(),old=(s->bias-(unsigned)s->top)&7u;if(top!=old)return 0;for(unsigned i=0;i<depth;i++){unsigned a=(g_fpu_tw>>(2*((top+i)&7)))&3u,b=(s->tw>>(2*((old+i)&7)))&3u;if(a!=b||memcmp(&g_st[i],&s->win[s->sp+i],8)||g_st_i64[i]!=s->shadows[s->sp+i])return 0;}return 1;}
int main(void){
 for(unsigned f=0;f<sizeof pairs/sizeof pairs[0];f++) { active_name=pairs[f].name; for(unsigned n=0;n<2000;n++){ active_iter=n;
  for(unsigned i=0;i<sizeof mem;i++)mem[i]=(unsigned char)rnd();
  {static const uint32_t special[]={0,0x80000000u,1,0x007fffffu,0x00800000u,0x7f800000u,0xff800000u,0x7fc01234u,0x7f801234u}; for(unsigned i=0;i<65536;i+=4) if((rnd()&7)==0) MEM32(i)=special[rnd()%9];}
  for(unsigned i=0;i<256;i++){uint64_t u=((uint64_t)rnd()<<32)|rnd();memcpy(&window[i],&u,8);shadow[i]=(int64_t)(((uint64_t)rnd()<<32)|rnd());}
  for(unsigned i=0;i<8;i++)for(unsigned j=0;j<4;j++)_xmm[i].u32[j]=rnd();edge_count=0;fs_base=rnd();
  for(unsigned i=0;i<8;i++)regs[i]=rnd(); for(unsigned i=0;i<4;i++)flags[i]=rnd();
  esp=0x1000+(rnd()&0x7ff8u);
  for(unsigned i=0;i<256;i++){uint32_t patterns[]={0,0x80000000u,1,0x7f800000u,0xff800000u,0x7fc01234u,0x7f801234u,rnd()};MEM32(0x4000+4*i)=patterns[(n+i)%8];}
  MEM32(esp+4)=rnd()&0xffffu;MEM32(esp+8)=rnd()%16;
  initialize_switch_data(active_name);
  if(!strcmp(active_name,"00651400")) MEM32(esp+12)=n%4;
  if(!strcmp(active_name,"006E8C60")){esp=0xe000;MEM32(esp+4)=0x3000;MEM32(esp+8)=0x3100;MEM32(0x3000)=0x4000;MEM32(0x3004)=0x4100;MEM32(0x3008)=0x4200;MEM32(0x4000)=0x4300;MEM32(0x4100)=0x4400;MEM32(0x4200)=0x4500;MEM32(0x430c)=0;MEM32(0x440c)=1;MEM32(0x4610)=((n>>1)&1)*0x200;MEM32(0x4614)=((n>>2)&1)*0x200;MEM32(0x400c)=0;MEM32(0x6004)=0x7000;MEM32(0x600c)=0x7000+((n&1)*16);}
  if(!strcmp(active_name,"006C6030")){esp=0xe000;MEM32(esp+4)=0x3000;MEM32(esp+8)=0x5000;MEM32(esp+12)=n&1;MEM32(esp+16)=0x9000;MEM32(esp+20)=0x8000;MEM32(esp+24)=0x7000;MEM8(0xD6F288)=n&1;MEM8(0x9000)=1;MEM16(0x9004)=n&7;MEM16(0x9006)=(n>>3)&7;MEM8(0x9010)=n%29;MEM8(0x9020)=0;}
  if(!strcmp(active_name,"00ADD240")){ecx=0x2000;esp=0xa000;MEM32(esp+4)=0x1000;MEM32(0x1004)=0x7000;MEM32(0x1014)=0x7200;MEM32(0x101c)=0x8000;MEM32(0x1024)=0x9000;MEM32(ecx)=rnd()%8;MEM32(ecx+4)=0x5000;MEM32(ecx+8)=rnd()%8;MEM32(ecx+12)=0x6000;MEM32(ecx+16)=rnd()%8;MEM32(ecx+20)=0x3000;MEM32(ecx+24)=rnd()%8;MEM32(ecx+28)=0x4000;}
  if(!strcmp(active_name,"0082BDE0")){ecx=0x2000;esp=0xa000;MEM32(esp+4)=0x3000;MEM32(0x3000)=rnd()%8;}
  if(!strcmp(active_name,"006058F0")){ecx=0x2000;esp=0xa000;MEM32(esp+4)=0x3000;MEM32(esp+8)=rnd()%16;}
  if(!strcmp(active_name,"006A34B0")){esp=0xa000;MEM32(esp+4)=0x1000;MEM32(esp+8)=0x3000;MEM32(esp+12)=0x5000;MEM32(0x1010)=rnd()%8;MEM32(0x100c)=0x7000;MEM32(0x1014)=0x8000;for(unsigned i=0;i<8;i++){MEM32(0x7000+4*i)=0x7800+16*i;MEM8(0x7804+16*i)=(uint8_t)(rnd()&1);}}
  g_fp_sp=(int)(rnd()%248);g_fp_top=0;g_fpu_top_bias=rnd()&7;g_fpu_tw=0xffff;g_fpu_sw=(uint16_t)rnd();g_fpu_cw=(uint16_t)(0x037f|((n&3)<<10));void_fpu_cmp=0x10000|(rnd()&0x4700);call_count=0;memset(call_log,0,sizeof call_log);
  save(&before);uint32_t control_trap=execute(pairs[f].control);unsigned control_tail=harness_tail_taken,control_tail_depth=harness_tail_depth;save(&after);unsigned c=status();load(&before);uint32_t local_trap=execute(pairs[f].local);unsigned result_depth=control_trap?trap_depth(control_trap):control_tail?control_tail_depth:pairs[f].depth;
  if(control_trap!=local_trap||control_tail!=harness_tail_taken||(control_tail&&control_tail_depth!=harness_tail_depth)||memcmp(mem,after.mem,sizeof mem)||memcmp(_xmm,after.xmm,sizeof _xmm)||memcmp(regs,after.regs,sizeof regs)||memcmp(flags,after.flags,sizeof flags)||!live_equal(&after,result_depth)||g_fpu_cw!=after.cw||edge_count!=after.edges||((g_fpu_sw^after.sw)&0x4700u)||status()!=c||call_count!=after.calls||memcmp(call_log,after.log,sizeof call_log)){size_t i=0;while(i<sizeof mem&&mem[i]==after.mem[i])i++;fprintf(stderr,"mismatch %s at %u trap=%08x/%08x mem_offset=%zu bytes=%02x/%02x xmm=%d regs=%d flags=%d calls=%u/%u log=%d top=%u/%u status=%x/%x\n",pairs[f].name,n,local_trap,control_trap,i,i<sizeof mem?mem[i]:0,i<sizeof mem?after.mem[i]:0,memcmp(_xmm,after.xmm,sizeof _xmm),memcmp(regs,after.regs,sizeof regs),memcmp(flags,after.flags,sizeof flags),call_count,after.calls,memcmp(call_log,after.log,sizeof call_log),lift32_top(),(after.bias-(unsigned)after.top)&7u,status(),c);if(result_depth){uint64_t a,b;memcpy(&a,&g_st[0],8);memcpy(&b,&after.win[after.sp],8);fprintf(stderr,"st0=%016llx/%016llx shadow=%016llx/%016llx\n",(unsigned long long)a,(unsigned long long)b,(unsigned long long)g_st_i64[0],(unsigned long long)after.shadows[after.sp]);}return 1;}
  for(unsigned j=0;j<guard_site_count;j++) if(!strcmp(guard_sites[j].name,pairs[f].name)&&guard_sites[j].observed&&!guard_sites[j].tested){uint32_t wanted=guard_sites[j].va;load(&before);current_site=0;forced_site=wanted;failed_site=0;if(!setjmp(guard_env)){expecting_guard=1;pairs[f].local();fprintf(stderr,"guard did not fail %08x\n",wanted);return 1;}expecting_guard=0;forced_site=0;if(failed_site!=wanted){fprintf(stderr,"wrong guard %08x/%08x\n",failed_site,wanted);return 1;}guard_sites[j].tested=1;}
 }
 for(unsigned j=0;j<guard_site_count;j++) if(!strcmp(guard_sites[j].name,pairs[f].name)&&!guard_sites[j].tested){fprintf(stderr,"guard site not exercised %s %08x\n",pairs[f].name,guard_sites[j].va);return 1;} printf("%s: 2000 states, 0 mismatches\n",pairs[f].name); fflush(stdout); } return 0;
}
'''
prototypes = '\n'.join(f'void control_{name}(void); void local_{name}(void);' for name in pairs)
table = 'struct pair { const char *name; void (*control)(void), (*local)(void); unsigned depth; };\nstatic const struct pair pairs[] = {' + ','.join(f'{{"{name}",control_{name},local_{name},{return_depths[name]}}}' for name in pairs) + '};\n'
main = main.replace('/* PAIRS */', prototypes + '\n' + table)
call_rows = ','.join(f'{{"{name}",0x{site:08X}u,{depth}}}' for name,site,depth in call_sites) or '{0,0,0}'
main = main.replace('/* CALL_SITES */', 'struct call_site { const char *name; uint32_t va; unsigned depth; };\nstatic const struct call_site call_sites[] = {' + call_rows + '};\nstatic const unsigned call_site_count = ' + str(len(call_sites)) + ';')
guard_rows = ','.join(f'{{"{name}",0x{site:08X}u,0,0}}' for name,site in guarded_sites) or '{0,0,0,0}'
main = main.replace('/* GUARD_SITES */', 'struct guard_site { const char *name; uint32_t va; int observed, tested; };\nstatic struct guard_site guard_sites[] = {' + guard_rows + '};\nstatic const unsigned guard_site_count = ' + str(len(guarded_sites)) + ';')
trap_rows = ','.join(f'{{"{name}",0x{site:08X}u,{depth}}}' for name,site,depth in trap_sites) or '{0,0,0}'
main = main.replace('/* TRAP_SITES */', 'struct trap_site { const char *name; uint32_t va; unsigned depth; };\nstatic const struct trap_site trap_sites[] = {' + trap_rows + '};\nstatic const unsigned trap_site_count = ' + str(len(trap_sites)) + ';')
switch_decls = []
switch_inits = []
for index, (name, base, raw) in enumerate(switch_data):
    switch_decls.append('static const unsigned char switch_data_%d[] = {%s};' % (index, ','.join(str(b) for b in raw)))
    switch_inits.append('if(!strcmp(name,"%s")) for(unsigned i=0;i<sizeof switch_data_%d;i++) MEM8(0x%08Xu+i)=switch_data_%d[i];' % (name,index,base,index))
main = main.replace('/* SWITCH_DATA */', '\n'.join(switch_decls) + '\nstatic void initialize_switch_data(const char *name) {' + ''.join(switch_inits) + '}')
float_test = ' || '.join(['!strcmp(name,"sub_%08X")' % target for target in sorted(float_returns)] + ['current_site==0x%08Xu' % site for site in sorted(float_return_sites)]) or '0'
main = main.replace('/* FLOAT_TARGETS */', 'static int is_float_stub(const char *name) { return ' + float_test + '; }')
tls_test = ' || '.join('site==0x%08Xu' % site for site in sorted(tls_sites)) or '0'
main = main.replace('/* TLS_SITES */', 'static int is_tls_site(uint32_t site) { return ' + tls_test + '; }')
(out / 'probe_main.c').write_text(main, encoding='utf-8')
ndk = Path.home() / 'AppData/Local/Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
vc = Path(sorted(glob.glob('C:/Program Files (x86)/Microsoft Visual Studio/*/BuildTools/VC/Tools/MSVC/*'))[-1])
sdk = Path('C:/Program Files (x86)/Windows Kits/10')
version = sorted((sdk / 'Include').iterdir())[-1].name
env = os.environ.copy()
env['INCLUDE'] = ';'.join(map(str, [vc/'include', sdk/'Include'/version/'ucrt', sdk/'Include'/version/'shared', sdk/'Include'/version/'um']))
env['LIB'] = ';'.join(map(str, [vc/'lib/x64', sdk/'Lib'/version/'ucrt/x64', sdk/'Lib'/version/'um/x64']))
objects = []
for source in ('probe_control', 'probe_local', 'probe_main'):
    obj = out / (source + '.obj')
    subprocess.run([str(ndk), '--target=x86_64-pc-windows-msvc', '-std=gnu11', '-O3', '-ffp-contract=off', '-fno-fast-math', '-fno-strict-aliasing', '-fwrapv', '-w', '-c', str(out/(source+'.c')), '-o', str(obj)], env=env, check=True, timeout=180)
    objects.append(str(obj))
exe = out / 'probe_one.exe'
subprocess.run([str(vc/'bin/Hostx64/x64/link.exe'), '/nologo', *objects, '/out:'+str(exe), '/subsystem:console', 'libcmt.lib', 'libvcruntime.lib', 'libucrt.lib', 'kernel32.lib'], env=env, check=True, timeout=90)
subprocess.run([str(exe)], check=True, timeout=90)
if args.json_summary:
    hot = {'006EB020', '006E8C60', '006BF520', '006FF690', '00651400',
           '006DBFA0', '006F4C40', '006C6030', '006B9B10'}
    print(json.dumps({'accepted': len(pairs), 'with_arith': with_arith,
                      'with_calls': with_calls, 'mismatches': 0,
                      'hot_accepted': [name for name in pairs if name in hot]}), flush=True)
