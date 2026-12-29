#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
int ss_fmod_dsp_stats_enabled(void);
void ss_fmod_dsp_note(uint32_t,uint32_t,unsigned,uint32_t);
static uint64_t now=1;
uint64_t ss_fmod_dsp_test_clock(void){return now;}
void ss_fmod_dsp_test_note(uint32_t f,uint32_t b,unsigned k,uint32_t n){}
#include <string.h>
#include <math.h>
#include <assert.h>
#ifdef _WIN32
#define strncasecmp _strnicmp
#else
#include <strings.h>
#define _putenv_s(k,v) setenv(k,v,1)
#endif
#define void_log(...) do { printf(__VA_ARGS__); printf("\n"); } while (0)
static uint64_t void_monotonic_ns(void){return now;}
static uint32_t g_ecx=0x100;
static uint32_t g_eax=37,g_edx=45;
static int music_profile;
static uint8_t mem[0x10000];
static uint8_t *addr(uint32_t a){
    switch(a){
        case 0xd775b0:return mem+4;
        case 0xd774a4:return mem+8;
        case 0xd89c94:return mem+12;
        case 0xd89cb0:return mem+16;
        case 0xd89ca8:return mem+17;
        case 0x100ec294:return mem+20;
        case 0xd84e28:return mem+24;
    }
    assert(a>=0x20 && a<sizeof mem);
    return mem+a;
}
#define GPTR(a) addr(a)
#define MEM8(a) (*addr(a))
#define MEMF(a) (*(float*)addr(a))
#define MEM32(a) (*(uint32_t*)addr(a))
static int void_vm_readable(uint32_t a,uint32_t n){return a>=0x20&&(uint64_t)a+n<=sizeof mem;}
/* PRODUCTION_MUSIC */

static void sample_cases(void){
    int16_t block[]={-32768,32767,0,0};
    MEM32(0xd775b0)=0x100; MEM32(0xd774a4)=0x800; MEM32(0xd89c94)=0x2000;
    MEM32(0xd84e28)=0xe000; MEM32(0xe00c)=1; MEM32(0xe010)=0xe100; MEM32(0xe100)=0x3da10c3d;
    MEM32(0x1b0)=2; MEM32(0x1b8)=1; MEM32(0x148)=0x400; MEM32(0x408)=0x780; MEM32(0x78c)=0xfadedead;
    MEMF(0x678)=0.37f; MEM8(0x49a)=1; MEM32(0x7388)=27;
    MEM32(0x100ec294)=0x8800; MEM32(0x8800)=0x8900; MEM32(0x8908)=0x9008;
    MEM32(0x8804)=0xd000; MEM32(0xd01c)=55000; MEM32(0xd120)=110000;
    MEM32(0x9158)=4; MEM32(0x915c)=0x9400;
    MEM32(0x943c)=0x11; MEM32(0x947c)=0x10580004; MEM32(0x9480)=1; MEM32(0x9498)=0xa000;
    MEMF(0x94d8)=0.8f; MEM32(0x9488)=55;
    MEMF(0xa040)=0.5f; MEM32(0xa024)=0xb000; MEM8(0xa061)=1; MEM32(0xa03c)=0xfffffff8;
    MEMF(0xb040)=0.1f; MEM8(0xb060)=1; MEM32(0xb03c)=0xc000; memcpy(addr(0xc000),"MuSiC",6);
    uint8_t copy[sizeof mem]; memcpy(copy,mem,sizeof mem);
    music_sample(block,4); now+=499999999; music_sample(block,4);
    assert(!memcmp(copy,mem,sizeof mem));
    now++; MEM32(0x1b0)=5; MEM32(0x148)=0xdeadbeef; MEM32(0x9158)=0xffffffff; music_sample(block,4);
    now+=500000000; MEM32(0x9158)=4; MEM32(0xb024)=0xa000; music_sample(block,4);
}

/* 86DC10 marks a matching slot as used and returns a boolean in AL. */
static uint32_t guest_result, calls;
static void original_lookup(void){
    ++calls;
    g_eax=guest_result;
    if ((g_eax&255)==1) MEM8(0x2641)=1;
}
static void cache_cases(void){
    g_ecx=0x1000;
    MEM32(0x1128)=0x2000;
    MEM32(0x1134)=1;
    MEM8(0x2640)=1;
    MEM32(0x2630)=1;
    MEM32(0x263c)=6454176;
    music_profile=1;
    guest_result=0xfedcba01;
    ss_audio_bank_cached(original_lookup);
    assert(g_eax==0xfedcba00 && !MEM8(0x2641));
    MEM32(0x2644)=0x06480001;
    ss_audio_bank_cached(original_lookup);
    assert(g_eax==guest_result && MEM8(0x2641)==1);
    music_profile=0;
    for(unsigned i=0;i<256;++i){
        MEM32(0x1124)=(i&1)?6:0;             /* other free slots */
        MEM32(0x1134)=(i&2)?2:1;             /* several cached slots */
        MEM8(0x2640)=!(i&4);                 /* preallocated */
        MEM32(0x2630)=(i&8)?2:1;             /* banks in project */
        MEM8(0x2118)=!!(i&16);               /* streamed */
        MEM32(0x263c)=(i&32)?0:6454176;      /* loaded bytes */
        MEM32(0x2644)=(i&64)?0x06480001:0;  /* FMOD handle */
        MEM8(0x2641)=0;
        guest_result=0xabcde000 | !(i&128);
        uint8_t expected[sizeof mem]; memcpy(expected,mem,sizeof mem);
        expected[0x2641]=!!i && !(i&128);
        ss_audio_bank_cached(original_lookup);
        assert(g_eax==(i?guest_result:0xabcde000));
        assert(g_ecx==0x1000 && g_edx==45 && !memcmp(expected,mem,sizeof mem));
    }
    assert(calls==258);
}
int main(void){
    _putenv_s("SS_FMOD_DSP_STATS","");if(ss_fmod_dsp_stats_enabled())return 1;
    _putenv_s("SS_FMOD_DSP_STATS","0");if(ss_fmod_dsp_stats_enabled())return 2;
    _putenv_s("SS_FMOD_DSP_STATS","1");if(!ss_fmod_dsp_stats_enabled())return 3;
    ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    ss_fmod_dsp_note(0x10055C82,0x80000002,1,480);
    ss_fmod_dsp_note(0x10055C82,0x10055D87,3,1);
    ss_fmod_dsp_note(0x1006C4AC,0x80000006,0,1024);
    now=5000000000ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"BEFORE_THRESHOLD\n");
    now=5000000001ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"AFTER_FIRST\n");
    now=5000000002ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"BEFORE_SECOND\n");
    now=10000000001ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"AFTER_SECOND\n");
    sample_cases();
    cache_cases();
    return 0;
}
