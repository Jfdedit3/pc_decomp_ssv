/* Opt-in native Havok traversal. Guest machine ownership serializes calls.
 * SS_HAVOK_NATIVE is captured on first entry after profile flags load; restart
 * the game after changing the flag. Counters describe this guest thread. */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"

__thread uint64_t ss_havok_native_calls,ss_havok_native_fallbacks,ss_havok_native_cold;
/* Exclusive entry rejection reasons; counters belong to this guest thread. */
__thread uint64_t ss_havok_native_reject_window,ss_havok_native_reject_cw;
__thread uint64_t ss_havok_native_reject_hostfp,ss_havok_native_reject_domain;
__thread uint64_t ss_havok_native_calls_003f,ss_havok_native_calls_027f;
#define HAVOK_COLD_COUNT() (++ss_havok_native_cold)
#define HAVOK_READABLE(a,n) void_vm_readable((a),(n))
/* Conservative production-FP guard for the interpreter experiment. A rare
 * signed-zero difference was observed under round-toward-negative when the
 * production oracle TU and strict native TU used different FP policies. */
static int p5m_default_fp(void) {
#if defined(__aarch64__)
    uint64_t control;__asm__ __volatile__("mrs %0, fpcr":"=r"(control));
    return control==0;
#elif defined(__x86_64__) || defined(_M_X64)
    return (_mm_getcsr()&0xE040u)==0;
#else
    return 0;
#endif
}
/* All external FP inputs of the MOPP interpreter: segment[8], parameter
 * record's xyz/w and scale, query transform + hit fraction, MOPP code info.
 * Bytecode itself is integer-encoded; it contains no inline float loads.
 * Integer scans preserve rejected signaling NaNs and host exception status.
 * Valid guest allocations and stable physics ownership remain required. */
static int havok_words(uint32_t address,unsigned count) {
    for(unsigned j=0;j<count;j++) {
        uint32_t b=MEM32(address+4*j)&0x7fffffffu;
        if(b>=0x7f800000u)return 0;
    }
    return 1;
}
static int havok_range(uint32_t address,unsigned bytes) {
    return address && (uint64_t)address+bytes<=UINT64_C(0x100000000) && HAVOK_READABLE(address,bytes);
}
static int havok_domain(uint32_t object,uint32_t stack) {
    if(!havok_range(stack,20) || !havok_range(object,0x58))return 0;
    uint32_t parameters=MEM32(stack+4),segment=MEM32(stack+12);
    uint32_t info=MEM32(object+0x10);
    if(!havok_range(parameters,32) || !havok_range(segment,32) || !havok_range(info,24))return 0;
    return havok_words(segment,8) && havok_words(parameters,4) && havok_words(parameters+0x14,1) &&
           havok_words(object+0x14,1) && havok_words(object+0x20,8) && havok_words(object+0x54,1) &&
           havok_words(info,4) && havok_words(info+0x14,1);
}

#include "ss_havok_mopp.h"

int ss_havok_native_try(void) {
    static int enabled=-1;
    if(enabled<0) { const char *s=getenv("SS_HAVOK_NATIVE"); enabled=s && !strcmp(s,"1"); }
    if(!enabled)return 0;
    uint64_t *reason=0;
    if(g_fp_sp<=32 || g_fp_sp>=224 || _fp_top)reason=&ss_havok_native_reject_window;
    else if(g_fpu_cw!=0x027F && g_fpu_cw!=0x003F)reason=&ss_havok_native_reject_cw;
    else if(!p5m_default_fp())reason=&ss_havok_native_reject_hostfp;
    else if(!havok_domain(g_ecx,g_esp))reason=&ss_havok_native_reject_domain;
    if(reason) { ++*reason;++ss_havok_native_fallbacks;return 0; }
    /* CURRENT lifted MOPP uses plain double arithmetic: neither its body,
     * fp_push/pop nor build_android.py invokes fp_pc/fp_round24. Thus 003F
     * intentionally shares the 027F cache. Adding float/24-bit rounding here
     * would diverge from that oracle. This is lifted-model equivalence, NOT
     * hardware PC=24 equivalence. Revalidate if PC lowering is introduced. */
    if(g_fpu_cw==0x003F)++ss_havok_native_calls_003f;
    else ++ss_havok_native_calls_027f;
    ++ss_havok_native_calls;
    ss_havok_mopp();
    return 1;
}

/* Present executes on the producer guest thread; TLS counters are per-thread. */
void ss_havok_native_frame(void) {
    static int enabled=-1;
    static unsigned frames;
    if(enabled<0) { const char *s=getenv("SS_HAVOK_NATIVE"); enabled=s && !strcmp(s,"1"); }
    if(!enabled)return;
    if(++frames%600==0)
        void_log("[havok-native] on=1 frame=%u calls=%llu fallbacks=%llu cold=%llu cw=%04X native003f=%llu native027f=%llu reject_window=%llu reject_cw=%llu reject_hostfp=%llu reject_domain=%llu",
                 frames,(unsigned long long)ss_havok_native_calls,
                 (unsigned long long)ss_havok_native_fallbacks,
                 (unsigned long long)ss_havok_native_cold,(unsigned)g_fpu_cw,
                 (unsigned long long)ss_havok_native_calls_003f,
                 (unsigned long long)ss_havok_native_calls_027f,
                 (unsigned long long)ss_havok_native_reject_window,
                 (unsigned long long)ss_havok_native_reject_cw,
                 (unsigned long long)ss_havok_native_reject_hostfp,
                 (unsigned long long)ss_havok_native_reject_domain);
}
