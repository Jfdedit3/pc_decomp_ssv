#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
int ss_fmod_native_dsp_enabled(uint32_t);
static unsigned char memory[4*1024*1024];
static int strict_null;
static void *addr(uint32_t a) {
    if(strict_null && a<0x1000)abort();
    if (a >= 0x10000000u) a = a - 0x10000000u + 0x100000u;
    if (a >= sizeof memory) abort();
    return memory+a;
}
#define ADDR(a) addr((uint32_t)(a))
#define MEM8(a) (*(uint8_t*)ADDR(a))
#define MEM16(a) (*(uint16_t*)ADDR(a))
#define MEM32(a) (*(uint32_t*)ADDR(a))
#define MEM64(a) (*(uint64_t*)ADDR(a))
#define LO8(a) ((uint8_t)(a))
#define LO16(a) ((uint16_t)(a))
#define HI8(a) ((uint8_t)((a)>>8))
#define SET_LO16(a,v) ((a)=((a)&0xFFFF0000u)|(uint16_t)(v))
#define SET_LO8(a,v) ((a)=((a)&0xFFFFFF00u)|(uint8_t)(v))
#define PUSH32(s,v) ((s)-=4,MEM32(s)=(uint32_t)(v))
#define POP32_VAL(s) ((s)+=4,MEM32((s)-4))
#define CMP_B(a,b) ((uint32_t)(a)<(uint32_t)(b))
#define CMP_BE(a,b) ((uint32_t)(a)<=(uint32_t)(b))
#define CMP_L(a,b) ((int32_t)(a)<(int32_t)(b))
#define CMP_LE(a,b) ((int32_t)(a)<=(int32_t)(b))
#define CMP_GE(a,b) ((int32_t)(a)>=(int32_t)(b))
#define CMP_NE(a,b) ((a)!=(b))
#define CMP_EQ(a,b) ((a)==(b))
#define TEST_Z(a,b) (!((a)&(b)))
#define TEST_NZ(a,b) (!!((a)&(b)))
#define FK_NONE 0
#define FK_CMP 1
#define FK_TEST 2
#define FK_ADD 3
#define FK_DEC 4
#define FK_INC 5
#define FK_EFLAGS 6
#define recomp_flags_pack(v,c,o,s) ((uint32_t)(v)==0?64u:0u)
#define CC_E 0
#define recomp_cond_cf(k,a,b,cc,c) ((k)==FK_EFLAGS?!!((a)&64):((a)==(b)))
#define FK_NARROW(k,n) ((k)+(n))
static uint32_t eax,ebx,ecx,edx,esp,ebp,esi,edi,flags[4];
#ifdef SS_DSP_TEST_WINDOW
#define RECOMP_X87_WINDOW
#define RECOMP_X87_SLOTS 256
static double g_st_win[256];
static int64_t g_st_i64_win[256];
static int g_fp_sp;
#define _st (*(double (*)[8])(g_st_win+g_fp_sp))
#define g_st _st
#define g_st_i64 (*(int64_t (*)[8])(g_st_i64_win+g_fp_sp))
#define g_fp_top _fp_top
static int window_start=128;
static void reset_fp(void) { g_fp_sp=window_start;memset(g_st_win,0,sizeof g_st_win);memset(g_st_i64_win,0,sizeof g_st_i64_win); }
#else
static double _st[8];
static int64_t g_st_i64[8];
static int g_fp_sp=128;
static void reset_fp(void) {memset(_st,0,sizeof _st);memset(g_st_i64,0,sizeof g_st_i64);}
#endif
#ifndef g_st
#define g_st _st
#endif
static uint16_t g_fpu_sw,g_fpu_tw;
static unsigned g_fpu_top_bias;
static uint64_t g_fp_round_mask,g_fp_store_mask;
#define g_fpu_cw _fpu_cw
#define g_fp_top _fp_top
static void void_lift_trap(uint32_t address,const char *instruction) { (void)address; (void)instruction; abort(); }
static int trace_x87;
static const char *trace_phase;
static unsigned trace_sequence;
static int _fp_top;
static inline void lift32_clear_c1(void);
static void seed_fp(void){for(unsigned i=0;i<8;i++){_st[i]=(double)(i+1)*1.23456789;g_st_i64[i]=(int64_t)(0x1234+i);}g_fpu_tw=0xFFFF;g_fpu_top_bias=0;g_fpu_sw=0;}
static unsigned fmod_physical_top(void){return (g_fpu_top_bias-(unsigned)_fp_top)&7;}
static void fmod_snapshot_fp(double *values,int64_t *shadows){
    unsigned top=fmod_physical_top();
    for(unsigned i=0;i<8;i++){
        unsigned physical=(top+i)&7;
        if(((g_fpu_tw>>(2*physical))&3)==3){values[physical]=0;shadows[physical]=0;}
        else{values[physical]=_st[i];shadows[physical]=g_st_i64[i];}
    }
}
#define RECOMP_REGS_LOCALS
#define RECOMP_ENTER(a) ((void)0)
#define RECOMP_REGS_OUT() ((void)0)
#define RECOMP_FLAGS_OUT() (flags[0]=_flag_k,flags[1]=_flag_a,flags[2]=_flag_b,flags[3]=_cf)
#define RECOMP_FLAGS_IN() (_flag_k=flags[0],_flag_a=flags[1],_flag_b=flags[2],_cf=flags[3])
#define RECOMP_CALL(fn) do { PUSH32(esp,0xDEAD0000u);RECOMP_FLAGS_OUT();fn(); }while(0)
#define FPU_CMP(a,b) ((a)<(b)?-1:(a)>(b)?1:(a)==(b)?0:2)
#define RECOMP_PF(v,shift) (!__builtin_parity((unsigned char)((v)>>(shift))))
static int _fpu_cmp;
#define void_fpu_cmp _fpu_cmp
static uint16_t _fpu_cw=0x37F;
typedef union {float f32[4];double f64[2];uint64_t u64[2];uint32_t u32[4];int32_t i32[4];uint16_t u16[8];int16_t i16[8];uint8_t u8[16];}xmm_t;
static xmm_t _xmm[8];
static xmm_t xmm_ld(uint32_t a){xmm_t x;memcpy(&x,ADDR(a),16);return x;}
static void xmm_st(uint32_t a,xmm_t x){memcpy(ADDR(a),&x,16);}
static float sse_f32(uint32_t u){float f;memcpy(&f,&u,4);return f;}
static unsigned backedges;
#define RECOMP_BACKEDGE() (++backedges)
