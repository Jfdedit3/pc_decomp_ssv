/* FMOD Ex 4.28.9 native scalar DSP kernels. No fast-math or contraction.
 * Deliberately opt-in; generated adapters preserve the guest ABI. */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <stdatomic.h>
#include <math.h>
#ifdef __aarch64__
#include <arm_neon.h>
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
#ifdef __ANDROID__
#include <android/log.h>
#endif
static float loadf(const void *p);
static void storef(void *p, float v);
static int bounded_poles(double a1,double a2);

int ss_fmod_finite_buffer(const void *buffer, size_t count, float bound)
{
    const unsigned char *p=buffer;
    uint32_t limit;memcpy(&limit,&bound,4);size_t i=0;
#ifdef __aarch64__
    const uint32x4_t magnitude=vdupq_n_u32(0x7FFFFFFFu);
    uint32x4_t most=vdupq_n_u32(0);
    for(;i+16<=count;i+=16) {   /* no early exit: the answer is nearly always yes */
        uint32x4_t a=vandq_u32(vld1q_u32((const uint32_t*)(p+4*i)),magnitude),b=vandq_u32(vld1q_u32((const uint32_t*)(p+4*i+16)),magnitude);
        uint32x4_t c=vandq_u32(vld1q_u32((const uint32_t*)(p+4*i+32)),magnitude),d=vandq_u32(vld1q_u32((const uint32_t*)(p+4*i+48)),magnitude);
        most=vmaxq_u32(vmaxq_u32(most,vmaxq_u32(a,b)),vmaxq_u32(c,d));
    }
    for(;i+4<=count;i+=4)most=vmaxq_u32(most,vandq_u32(vld1q_u32((const uint32_t*)(p+4*i)),magnitude));
    if(vmaxvq_u32(most)>limit)return 0;
#endif
    for(;i<count;++i) {
        uint32_t bits;memcpy(&bits,p+4*i,4);
        if((bits&0x7FFFFFFFu)>limit)return 0;
    }
    return 1;
}

/* Reverb uses a stricter entry domain than the feed-forward kernels: reject
 * subnormal samples as well as NaN/Inf, before any guest write. Zero is valid.
 * Bit tests make this independent of the host's current FTZ/DAZ setting. */
int ss_fmod_reverb_buffer(const void *buffer, size_t count, float bound)
{
    const unsigned char *p=buffer;
    uint32_t limit;memcpy(&limit,&bound,4);size_t i=0;
#ifdef __aarch64__
    for(;i+4<=count;i+=4) {
        uint32x4_t bits=vandq_u32(vld1q_u32((const uint32_t*)(p+4*i)),vdupq_n_u32(0x7FFFFFFFu));
        uint32x4_t tiny=vandq_u32(vcgtq_u32(bits,vdupq_n_u32(0)),vcltq_u32(bits,vdupq_n_u32(0x00800000u)));
        if(vmaxvq_u32(bits)>limit || vmaxvq_u32(tiny))return 0;
    }
#elif defined(__SSE2__) || defined(_M_X64)
    for(;i+4<=count;i+=4) {
        __m128i bits=_mm_and_si128(_mm_loadu_si128((const __m128i*)(p+4*i)),_mm_set1_epi32(0x7FFFFFFF));
        __m128i tiny=_mm_and_si128(_mm_cmpgt_epi32(bits,_mm_setzero_si128()),_mm_cmpgt_epi32(_mm_set1_epi32(0x00800000),bits));
        if(_mm_movemask_epi8(_mm_or_si128(tiny,_mm_cmpgt_epi32(bits,_mm_set1_epi32((int)limit)))))return 0;
    }
#endif
    for(;i<count;++i) {
        uint32_t bits;memcpy(&bits,p+4*i,4);bits&=0x7FFFFFFFu;
        if(bits>limit || (bits && bits<0x00800000u))return 0;
    }
    return 1;
}

/* Literal double transcription needs no recurrence/stability bound. Only
 * special entry values are excluded; finite inputs may overflow internally,
 * with the same operation/spill sequence as the lifted double model. */
int ss_fmod_reverb_parameters(const void *object,uint32_t frames)
{
    (void)frames;
    const unsigned char *s=object;
    for(unsigned off=0x10;off<0x2D0;off+=4) {
        if(off>=0xF4 && off<0x1FC)continue;
        if(off==0x14 || off==0x6C || off==0x70 || off==0x1F4 || off==0x1F8 ||
           off==0x280 || off==0x298 || off==0x2A8 || off==0x2BC)continue;
        if(!ss_fmod_reverb_buffer(s+off,1,0x1.fffffep127f))return 0;
    }
    return 1;
}

#ifdef __ANDROID__
/* Explicit diagnostic: one serialized entry snapshot after 5000 calls. The
 * records contain guest addresses and bytes; offline tooling relocates them.
 * This performs file I/O and must never be enabled during acceptance timing. */
void ss_fmod_reverb_capture(const void *base,uint32_t object,uint32_t stack)
{
    static int enabled=-1;
    static unsigned calls;
    if(enabled<0) {const char *s=getenv("SS_REVERB_CAPTURE");enabled=s&&!strcmp(s,"1");}
    if(!enabled || ++calls!=5000)return;
    extern const char *void_data_dir(void);
    char path[1200];snprintf(path,sizeof path,"%s/p5k-reverb.bin",void_data_dir());
    FILE *f=fopen(path,"wb");if(!f)return;
    const unsigned char *m=base;
    uint32_t frames,channels;memcpy(&frames,m+stack+16,4);memcpy(&channels,m+stack+12,4);
    uint32_t pointers[20],lengths[20],count=0;
    pointers[count]=object;lengths[count++]=0x5AC;
    pointers[count]=stack;lengths[count++]=32;
    pointers[count]=0x100CEC18;lengths[count++]=8;
    for(unsigned i=0;i<2;++i){memcpy(&pointers[count],m+stack+4+4*i,4);lengths[count++]=4*frames*channels;}
    const unsigned offsets[]={4,0x1F4,0x1F8};
    for(unsigned i=0;i<3;++i){memcpy(&pointers[count],m+object+offsets[i],4);lengths[count++]=i==0?4*frames:i==1?32:96;}
    for(unsigned j=0;j<12;++j){
        unsigned po=j<8?0x2D4+4*j:j==8?0x43C:j==9?0x510:0x574+4*(j-10);
        unsigned mo=j<8?0x39C+4*j:j==8?0x4C0:j==9?0x550:0x594+4*(j-10);
        uint32_t mask;memcpy(&mask,m+object+mo,4);
        memcpy(&pointers[count],m+object+po,4);lengths[count++]=4*(mask+1);
    }
    fwrite(&count,4,1,f);
    for(unsigned i=0;i<count;++i){fwrite(&pointers[i],4,1,f);fwrite(&lengths[i],4,1,f);fwrite(m+pointers[i],1,lengths[i],f);}
    fclose(f);
}
#endif

/* Batch independent outputs so float spill-rounding chains can run in
 * parallel. Guest writes/conversion/control flow remain in the adapter.
 * Domain checks exclude all input/output/guest-scratch overlap. */
void ss_fmod_mpeg_batch(const void *table, const void *input, uint32_t phase,
                        double scale, float *restrict sums, float *restrict scaled)
{
    const unsigned char *w=table,*in=input;
    for(unsigned i=0;i<16;++i)
        sums[i]=(float)((double)loadf(w+4*(16-phase+32*i))*(double)loadf(in+64*i));
    for(unsigned i=0;i<15;++i)
        sums[17+i]=(float)(-(double)loadf(w+4*(495+phase-32*i))*(double)loadf(in+64*(15-i)));
    for(unsigned j=1;j<16;++j) {
        for(unsigned i=0;i<16;++i) {
            double p=(double)loadf(w+4*(16-phase+32*i+j))*(double)loadf(in+64*i+4*j);
            sums[i]=(float)(j&1?(double)sums[i]-p:(double)sums[i]+p);
        }
        for(unsigned i=0;i<15;++i) {
            double p=(double)loadf(w+4*(495+phase-32*i-j))*(double)loadf(in+64*(15-i)+4*j);
            sums[17+i]=(float)((double)sums[17+i]-p);
        }
    }
    unsigned center=528-phase;
    sums[16]=(float)((double)loadf(w+4*center)*(double)loadf(in+1024));
    sums[16]=(float)((double)loadf(w+4*(center+2))*(double)loadf(in+1032)+(double)sums[16]);
    for(unsigned j=4;j<16;j+=2)
        sums[16]=(float)((double)sums[16]+(double)loadf(w+4*(center+j))*(double)loadf(in+1024+4*j));
    for(unsigned i=0;i<32;++i)scaled[i]=(float)((double)sums[i]*scale);
}

int ss_fmod_mpeg_domain(const void *table, const void *input, const void *output, const void *guest_stack,
                        uint32_t phase, uint32_t stride, double scale, const void *scale_address)
{
    if(phase>15 || stride>16 || !isfinite(scale) || fabs(scale)>1e10)return 0;
    uintptr_t dst=(uintptr_t)output,tab=(uintptr_t)table,src=(uintptr_t)input;
    uintptr_t stk=(uintptr_t)guest_stack,sc=(uintptr_t)scale_address;
    size_t outs=31*(size_t)stride*2+2,tabs=(543-phase)*4,ins=271*4;
    if((dst<sc+8 && sc<dst+outs)||(stk<sc+8 && sc<stk+0x60))return 0;
    if((dst<tab+tabs && tab<dst+outs)||(dst<src+ins && src<dst+outs))return 0;
    if((stk<tab+tabs && tab<stk+0x60)||(stk<src+ins && src<stk+0x60)||
       (stk<dst+outs && dst<stk+0x60))return 0;
    return ss_fmod_finite_buffer(table,543-phase,1e10f) && ss_fmod_finite_buffer(input,271,1e10f);
}

static int bounded_poles(double a1,double a2)
{
    if(fabs(a1)>2.0 || fabs(a2)>1.0)return 0;
    double discriminant=a1*a1-4*a2,radius;
    if(discriminant<0)radius=sqrt(a2);
    else {double root=sqrt(discriminant);radius=fmax(fabs((-a1+root)*0.5),fabs((-a1-root)*0.5));}
    /* Reserve 1e-4 against root calculation error. With r<=.999 the
     * second-order impulse-response absolute sum is <=1e6. Even accounting
     * for float spill error, the admitted 1e10 inputs remain far below FLT_MAX. */
    return isfinite(radius) && radius<=0.9989;
}

/* A conservative bounded domain makes every scalar operation finite for a
 * complete call, including feedback. Other calls use a pristine original
 * function, since embedding fallback blocks can alter compiler NaN selection.
 * This is intentionally narrower than all stable biquads (pole radius < .999).
 * Partially overlapping buffers introduce additional feedback and are excluded. */
int ss_fmod_filter_domain(uint32_t function, const void *object, const void *input,
                          const void *output, uint32_t frames, uint32_t channels, float bias)
{
    const unsigned char *s = object, *in = input;
    if (!frames || frames>16384 || !channels || channels>16 || !isfinite(bias) || fabsf(bias)>1e10f) return 0;
    size_t bytes = (size_t)frames*channels*4;
    uintptr_t src=(uintptr_t)input, dst=(uintptr_t)output, obj=(uintptr_t)object;
    if(dst!=src && ((dst>src && dst-src<bytes)||(src>dst && src-dst<bytes)))return 0;
    if((obj>=src && obj-src<bytes)||(src>=obj && src-obj<0x2A0)||
       (obj>=dst && obj-dst<bytes)||(dst>=obj && dst-obj<0x2A0))return 0;
    unsigned end=function==0x10055C82u?0x25C:0x2A0;
    for(unsigned off=0x144;off<end;off+=4) {
        float v=loadf(s+off);
        if(!isfinite(v)||fabsf(v)>1e10f)return 0;
    }
    if(function==0x10055C82u) {
        double a0=fabs((double)loadf(s+0x244));
        if(a0<1e-10 || !bounded_poles((double)loadf(s+0x248)/(double)loadf(s+0x244),(double)loadf(s+0x24C)/(double)loadf(s+0x244)) ||
           (fabs((double)loadf(s+0x250))+fabs((double)loadf(s+0x254))+fabs((double)loadf(s+0x258)))/a0>8)return 0;
    } else {
        if(!bounded_poles(loadf(s+0x250),loadf(s+0x254)) ||
           !bounded_poles(loadf(s+0x260),loadf(s+0x264)) ||
           fabs((double)loadf(s+0x24C))>8 || fabs((double)loadf(s+0x258))+fabs((double)loadf(s+0x25C))>8 ||
           fabs((double)loadf(s+0x268))+fabs((double)loadf(s+0x26C))>8)return 0;
    }
    return ss_fmod_finite_buffer(in,bytes/4,1e10f);
}

int ss_fmod_biquad_mono_finite(const void *object, const void *input, float bias)
{
    const unsigned char *s = object;
    const unsigned offsets[] = {0x144,0x184,0x1C4,0x204,0x244,0x248,0x24C,0x250,0x254,0x258};
    uint32_t bits;
    memcpy(&bits, input, 4);
    if ((bits & 0x7F800000u) == 0x7F800000u) return 0;
    memcpy(&bits, &bias, 4);
    if ((bits & 0x7F800000u) == 0x7F800000u) return 0;
    for (unsigned i=0;i<sizeof offsets/sizeof offsets[0];++i) {
        memcpy(&bits,s+offsets[i],4);
        if ((bits & 0x7F800000u) == 0x7F800000u) return 0;
    }
    return loadf(s+0x244)!=0.0f;
}

int ss_fmod_recursive_mono_finite(const void *object, double input)
{
    const unsigned char *s = object;
    uint64_t bits;
    memcpy(&bits, &input, 8);
    if ((bits & UINT64_C(0x7FF0000000000000)) == UINT64_C(0x7FF0000000000000)) return 0;
    for (unsigned i = 0; i < 13; ++i) {
        uint32_t f;
        unsigned offset = i < 4 ? 0x14C + i*4 : 0x24C + (i-4)*4;
        memcpy(&f, s + offset, 4);
        if ((f & 0x7F800000u) == 0x7F800000u) return 0;
    }
    return 1;
}

/* DSP switches are read frequently, and the Windows CRT getenv lock costs
 * more than an entire MPEG synthesis call in the host harness. Scan the live
 * environment instead of caching values: sequential setenv/_putenv changes
 * remain visible. Environment mutation concurrent with a mixer call is outside
 * this API's ownership contract (as with getenv's returned string pointers).
 * Android uses the same lookup; only the platform environment symbol differs. */
#ifndef _WIN32
extern char **environ;
#endif
static const char *ss_fmod_env(const char *key)
{
#ifdef _WIN32
    char **entries=_environ;
#else
    char **entries=environ;
#endif
    size_t n=strlen(key);
    if(entries)for(;*entries;++entries) {
        const char *entry=*entries;
#ifdef _WIN32
        if((entry[0]|32)==(key[0]|32) && !_strnicmp(entry,key,n) && entry[n]=='=')return entry+n+1;
#else
        if(entry[0]==key[0] && !strncmp(entry,key,n) && entry[n]=='=')return entry+n+1;
#endif
    }
    return NULL;
}

/* This internal SFX processor includes dry input (1006D128..1006D137).
 * Remove only the effect: unity dry pass-through, including disabled-mask lanes.
 * Settings are imported before audio starts and immutable during a game run. */
int ss_fmod_reverb_bypass(void *output, const void *input, uint32_t frames, uint32_t channels)
{
    static int enabled = -1;
    if (enabled < 0) {
        const char *value = ss_fmod_env("SS_FMOD_NO_REVERB");
        enabled = value && !strcmp(value, "1");
    }
    if (!enabled) return 0;
    if (!channels || channels > 8 || frames > UINT32_MAX / (4u * channels)) return 0;
    size_t bytes = (size_t)frames * channels * sizeof(float);
    if (bytes && (!output || !input)) return 0;
    if (bytes) memmove(output, input, bytes);
    return 1;
}

/* Guest functions with a native replacement. Whole-block loops can also be
 * switched by their guest address, leaving the older kernel as the fallback. */
static const uint32_t dsp_addresses[] = {
    0x10055C82u, 0x100573D7u, 0x1004F180u, 0x1006C4ACu, 0x10081C3Fu,
    0x10081F65u, 0x100865A4u, 0x10085997u, 0x1005B108u, 0x100824F8u, 0x10083E8Eu,
    0x1006C86Au, 0x10055D87u, 0x100A09A0u, 0x1004DE9Cu, 0x1004DDE0u, 0x10062404u, 0x10062220u, 0x10050D7Au, 0x10051CD0u, 0x10055EE3u, 0x1005B46Fu, 0x100576D1u, 0x1006D0CBu,
};
enum { DSP_REVERB_BLOCK = 11, DSP_BIQUAD_BLOCK = 12, DSP_MEMSET = 13,
       DSP_MATRIX6 = 18, DSP_PCM16 = 19, DSP_BIQUAD6 = 20, DSP_EQ6 = 21, DSP_RECURSIVE6 = 22, DSP_REVERB6 = 23 };
#define DSP_STATS_BIT (1u << 30)
#define DSP_KNOWN_BIT (1u << 31)

static uint32_t dsp_read_switches(void)
{
    const char *on = ss_fmod_env("SS_FMOD_NATIVE_DSP");
    const char *disabled = ss_fmod_env("SS_FMOD_NATIVE_DSP_DISABLE");
    const char *stats = ss_fmod_env("SS_FMOD_DSP_STATS");
    const unsigned count = sizeof dsp_addresses / sizeof dsp_addresses[0];
    uint32_t mask = on && !strcmp(on, "1") ? (1u << count) - 1 : 0;
    const char *kernels = ss_fmod_env("SS_NATIVE_KERNELS");
    if (kernels && !strcmp(kernels, "0")) mask &= ~((1u << DSP_MATRIX6) | (1u << DSP_PCM16) | (1u << DSP_BIQUAD6) | (1u << DSP_EQ6) | (1u << DSP_RECURSIVE6) | (1u << DSP_REVERB6));
    /* Exact comma-separated guest addresses, without 0x. Unknowns ignored. */
    if (disabled) {
        while (*disabled) {
            char *end;
            unsigned long value = strtoul(disabled, &end, 16);
            if (end != disabled && (!*end || *end == ','))
                for (unsigned i = 0; i < count; ++i)
                    if (value == dsp_addresses[i]) mask &= ~(1u << i);
            while (*disabled && *disabled != ',') ++disabled;
            if (*disabled) ++disabled;
        }
    }
    if (stats && !strcmp(stats, "1")) mask |= DSP_STATS_BIT;
    return mask | DSP_KNOWN_BIT;
}

/* android_main.c sets these variables before the first guest instruction and
 * never changes them, so the game reads them once: the lookups cost 1.6 % of
 * the process on a Cortex-A73. Test builds keep reading the live environment. */
static inline uint32_t dsp_switches(void)
{
#ifdef SS_FMOD_DSP_TEST
    return dsp_read_switches();
#else
    static _Atomic uint32_t cached;
    uint32_t mask = atomic_load_explicit(&cached, memory_order_relaxed);
    if (__builtin_expect(!mask, 0)) {
        mask = dsp_read_switches();
        atomic_store_explicit(&cached, mask, memory_order_relaxed);
    }
    return mask;
#endif
}

int ss_fmod_native_dsp_enabled(uint32_t address)
{
    uint32_t mask = dsp_switches();
    for (unsigned i = 0; i < sizeof dsp_addresses / sizeof dsp_addresses[0]; ++i)
        if (address == dsp_addresses[i]) return mask >> i & 1;
    return 0;
}

/* Coverage telemetry is independent of the native switch. No guest pointers
 * retained. Calls/frames are function-entry counts; regions are arithmetic
 * block visits, not a CPU-time percentage. Serialized guest execution is the
 * normal caller, but the short lock also protects future parallel callers. */
int ss_fmod_dsp_stats_enabled(void)
{
    return !!(dsp_switches() & DSP_STATS_BIT);
}

static uint64_t dsp_now_ns(void)
{
#ifdef SS_FMOD_DSP_TEST
    extern uint64_t ss_fmod_dsp_test_clock(void);
    return ss_fmod_dsp_test_clock();
#else
    struct timespec ts;
#ifdef __ANDROID__
    clock_gettime(CLOCK_MONOTONIC, &ts);
#else
    timespec_get(&ts, TIME_UTC);
#endif
    return (uint64_t)ts.tv_sec*UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
#endif
}

void ss_fmod_dsp_note(uint32_t function, uint32_t branch, unsigned kind, uint32_t samples)
{
#ifdef SS_FMOD_DSP_TEST
    extern void ss_fmod_dsp_test_note(uint32_t, uint32_t, unsigned, uint32_t);
    ss_fmod_dsp_test_note(function,branch,kind,samples);
#endif
    struct counter { uint32_t function, branch; uint64_t calls, samples, native_calls, native_samples, native, exceptional, lifted; };
    static struct counter rows[1024];
    static unsigned used;
    static uint64_t last;
    static atomic_flag lock = ATOMIC_FLAG_INIT;
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {}
    unsigned row;
    for (row=0; row<used; ++row) if(rows[row].function==function && rows[row].branch==branch) break;
    if(row==used && used<1024) { rows[used].function=function;rows[used].branch=branch;++used; }
    if(row<used) {
        if(kind==0) {++rows[row].calls;rows[row].samples+=samples;}
        if(kind==1) {++rows[row].native_calls;rows[row].native_samples+=samples;}
        if(kind==2) ++rows[row].exceptional;
        if(kind==3) ++rows[row].native;
        if(kind==4) ++rows[row].lifted;
    }
    uint64_t now=dsp_now_ns();
    if(!last)last=now;
    if(now>=last && now-last>=UINT64_C(5000000000)) {
        for(unsigned i=0;i<used;++i) {
            char line[384];
            snprintf(line,sizeof line,"[ss-fmod-dsp] fn=%08X branch=%08X calls=%llu samples=%llu native_calls=%llu native_samples=%llu native_regions=%llu exceptional_regions=%llu lifted_regions=%llu",
                rows[i].function,rows[i].branch,(unsigned long long)rows[i].calls,(unsigned long long)rows[i].samples,
                (unsigned long long)rows[i].native_calls,(unsigned long long)rows[i].native_samples,
                (unsigned long long)rows[i].native,(unsigned long long)rows[i].exceptional,(unsigned long long)rows[i].lifted);
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO,"SplitSecond","%s",line);
#else
            fprintf(stderr,"%s\n",line);
#endif
        }
        last=now; /* cumulative counters; one batch per five seconds */
    }
    atomic_flag_clear_explicit(&lock, memory_order_release);
}

/* sub_100573D7 mono recursive filter, 1005741F..100574D8.
 * input was already loaded by the lifted prefix. Preserve the float spills
 * between the three recurrences and the unrounded final output accumulator. */
void ss_fmod_recursive_mono_sample(void *object, double input, float bias,
                                  void *output, void *sx, void *sy, void *sz,
                                  void *bias_state)
{
    unsigned char *s = object;
    double v = input + (double)bias;
    v *= (double)loadf(s + 0x24C);
    v -= (double)loadf(s + 0x14C) * (double)loadf(s + 0x250);
    v -= (double)loadf(s + 0x254) * (double)loadf(s + 0x150);
    storef(sx, (float)v);
    v = (double)loadf(s + 0x14C) * (double)loadf(s + 0x258);
    v += (double)loadf(s + 0x25C) * (double)loadf(s + 0x150);
    v -= (double)loadf(s + 0x260) * (double)loadf(s + 0x154);
    v -= (double)loadf(s + 0x264) * (double)loadf(s + 0x158);
    storef(sy, (float)v);
    v = (double)loadf(s + 0x154) * (double)loadf(s + 0x268);
    v += (double)loadf(s + 0x26C) * (double)loadf(s + 0x158);
    storef(sz, (float)v);
    storef(s + 0x150, loadf(s + 0x14C));
    storef(s + 0x158, loadf(s + 0x154));
    storef(bias_state, -bias);
    storef(s + 0x14C, loadf(sx));
    v = (double)loadf(sy) + (double)loadf(sx);
    storef(s + 0x154, (float)v);
    v += (double)loadf(sz);
    storef(output, (float)v);
}

static float loadf(const void *p) { float v; memcpy(&v, p, 4); return v; }
static void storef(void *p, float v) { memcpy(p, &v, 4); }

/* sub_10055C82, 10055CB5..10055D3E. Keep every original float spill and
 * operation order; the lifted x87 model uses double, not long double.
 * Scratch slots are guest stack arguments overwritten by the original.
 * No restrict: forward/in-place/partially overlapping buffers are permitted.
 * Caller retains loop registers, flags, x87 bias and scheduler backedges. */
void ss_fmod_biquad_mono_sample(void *object, const void *input, void *output,
                               float bias, void *scratch_x, void *scratch_y)
{
    unsigned char *s = object;
    float x = (float)((double)loadf(input) + (double)bias);
    storef(scratch_x, x);
    double v = (double)loadf(s + 0x254) * (double)loadf(s + 0x144);
    double t = (double)loadf(scratch_x) * (double)loadf(s + 0x250);
    v += t;
    t = (double)loadf(s + 0x258) * (double)loadf(s + 0x184);
    v += t;
    t = (double)loadf(s + 0x248) * (double)loadf(s + 0x1C4);
    v -= t;
    t = (double)loadf(s + 0x24C) * (double)loadf(s + 0x204);
    v -= t;
    v /= (double)loadf(s + 0x244);
    storef(scratch_y, (float)v);
    storef(s + 0x184, loadf(s + 0x144));
    storef(s + 0x144, loadf(scratch_x));
    storef(s + 0x204, loadf(s + 0x1C4));
    storef(s + 0x1C4, loadf(scratch_y));
    storef(output, loadf(scratch_y));
}

#include "ss_fmod_mpeg.inc"
#include "ss_fmod_reverb.inc"
#include "ss_fmod_reverb6.inc"
#include "ss_fmod_blocks.inc"
