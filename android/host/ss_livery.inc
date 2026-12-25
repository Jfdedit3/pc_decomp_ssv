/* Opt-in livery diagnostics. Guest calls are serialized by the machine lock;
 * TLS timers survive a readback's temporary machine loan to other threads. */
#include "ss_livery.h"
#include <unistd.h>
#include <sys/syscall.h>
#include <unwind.h>
#include <dlfcn.h>
static int livery_flag(const char *name) { const char *s = getenv(name); return s && s[0]=='1' && !s[1]; }
int ss_livery_trace(void) { static int v=-1; if(v<0)v=livery_flag("SS_LIVERY_TRACE"); return v; }
int ss_livery_cache(void) { static int v=-1; int x=__atomic_load_n(&v,__ATOMIC_RELAXED); if(x<0) { x=livery_flag("SS_LIVERY_CACHE");__atomic_store_n(&v,x,__ATOMIC_RELAXED); } return x; }
static int livery_mt(void) { static int v=-1; if(v<0)v=livery_flag("SS_LIVERY_MT"); return v; }
static _Thread_local uint64_t livery_begin[2];
static _Thread_local uint32_t livery_object, livery_caller;
static _Thread_local int livery_in_bake;
static _Thread_local uint32_t livery_site_target,livery_site_pc;
void ss_livery_site(uint32_t target,uint32_t site) { livery_site_target=target;livery_site_pc=site; }
static uint64_t livery_frame, livery_ticks, livery_arms, livery_bakes, livery_packs, livery_reads, livery_skips, livery_bake_ns, livery_pack_ns;
static uint64_t livery_surface_reads;
typedef struct { uintptr_t pc[12];unsigned n; } livery_stack;
static _Unwind_Reason_Code livery_unwind(struct _Unwind_Context *context,void *arg)
{
    livery_stack *s=arg;if(s->n==12)return _URC_END_OF_STACK;
    s->pc[s->n++]=_Unwind_GetIP(context);return _URC_NO_REASON;
}
static void livery_read_stack(void)
{
    livery_stack s={0};Dl_info info;
    uintptr_t base=dladdr((void *)&livery_read_stack,&info) && info.dli_fbase ? (uintptr_t)info.dli_fbase : 0;
    _Unwind_Backtrace(livery_unwind,&s);
    char line[384];int used=snprintf(line,sizeof line,"[livery-stack] frame=%llu",(unsigned long long)livery_frame);
    for(unsigned i=0;i<s.n && used>0 && (size_t)used<sizeof line-24;++i) {
        Dl_info owner;if(!dladdr((void *)s.pc[i],&owner)||(uintptr_t)owner.dli_fbase!=base)break;
        used+=snprintf(line+used,sizeof line-used," +%lx",(unsigned long)(s.pc[i]-base));
    }
    void_log("%s",line);
}
void ss_livery_surface(uint32_t src,uint32_t mem,uint32_t w,uint32_t h,uint32_t format,uint32_t pool,uint32_t level)
{
    if(!ss_livery_trace())return;
    static int stack_done;
    if(format==116 && !livery_in_bake && (!stack_done || (stack_done==1 && livery_frame>=3600))) { ++stack_done;livery_read_stack(); }
    __atomic_fetch_add(&livery_surface_reads,1,__ATOMIC_RELAXED);
    if(!(livery_frame%30))void_log("[livery-surface] frame=%llu tid=%ld src=%08X mem=%08X size=%ux%u format=%u pool=%u level=%u in_bake=%d",(unsigned long long)livery_frame,(long)syscall(SYS_gettid),src,mem,w,h,format,pool,level,livery_in_bake);
}
static uint32_t livery_last[5];
static int livery_seen;
int ss_livery_baking(void) { return livery_in_bake; }
static void livery_state(const char *event, uint32_t object, uint32_t caller)
{
    if (!object) return;
    uint32_t v[5]={MEM32(object+0xFD8),MEM32(object+0xFDC),MEM32(object+0x30),MEM32(object+0xFD4),MEM8(0xD01C6C)};
    if (!livery_seen || memcmp(v,livery_last,sizeof v) || !(livery_frame%30)) {
        void_log("[livery-state] frame=%llu event=%s tid=%ld object=%08X caller=%08X state=%u index=%d count=%u fd4=%08X mt=%u fe0=%u fe4=%08X fe8=%08X ticks=%llu arms=%llu",
            (unsigned long long)livery_frame,event,(long)syscall(SYS_gettid),object,caller,v[0],(int32_t)v[1],v[2],v[3],v[4],MEM8(object+0xFE0),MEM32(object+0xFE4),MEM32(object+0xFE8),(unsigned long long)livery_ticks,(unsigned long long)livery_arms);
        memcpy(livery_last,v,sizeof v);livery_seen=1;
    }
}
void ss_livery_enter(uint32_t pc,uint32_t object,uint32_t caller)
{
    /* RECOMP_CALL pushes a synthetic return token. Record the pinned static
     * call instruction instead; consume it so indirect entries cannot reuse it. */
    caller=livery_site_target==pc ? livery_site_pc : 0;
    livery_site_target=0;
    if (pc==0x4209A0 && livery_mt()) MEM8(0xD01C6C)=1;
    if (pc==0xA1EEC0) ++livery_in_bake;
    if (!ss_livery_trace()) return;
    if (pc==0x4209A0) { ++livery_ticks;livery_object=object;livery_caller=caller;livery_state("tick-in",object,caller); }
    else if (pc==0x41FDA0) { ++livery_arms; livery_state("arm",object,caller); }
    else if (pc==0xA1EEC0 || pc==0xA1ECB0) {
        int i=pc==0xA1ECB0; livery_begin[i]=void_perf_now_ns();
        if (!i && !(livery_frame%30)) void_log("[livery-bake] frame=%llu tid=%ld caller=%08X",(unsigned long long)livery_frame,(long)syscall(SYS_gettid),caller);
    }
}
void ss_livery_leave(uint32_t pc)
{
    if (ss_livery_trace()) {
        if(pc==0x4209A0) livery_state("tick-out",livery_object,livery_caller);
        else if(pc==0xA1EEC0) { __atomic_fetch_add(&livery_bake_ns,void_perf_now_ns()-livery_begin[0],__ATOMIC_RELAXED);__atomic_fetch_add(&livery_bakes,1,__ATOMIC_RELAXED); }
        else if(pc==0xA1ECB0) { __atomic_fetch_add(&livery_pack_ns,void_perf_now_ns()-livery_begin[1],__ATOMIC_RELAXED);__atomic_fetch_add(&livery_packs,1,__ATOMIC_RELAXED); }
    }
    if(pc==0xA1EEC0) --livery_in_bake;
}
void ss_livery_read(uint32_t src,uint32_t dst,uint32_t w,uint32_t h,int skipped)
{
    if(!ss_livery_trace())return;
    ++livery_reads;livery_skips+=skipped;
    if(!(livery_frame%30))void_log("[livery-read] frame=%llu tid=%ld src=%08X dst=%08X size=%ux%u skip=%d",(unsigned long long)livery_frame,(long)syscall(SYS_gettid),src,dst,w,h,skipped);
}
void ss_livery_present(void)
{
    if(!ss_livery_trace())return;
    ++livery_frame;
    if(livery_frame==1)void_log("[livery-flags] trace=1 mt_override=%d cache=%d",livery_mt(),ss_livery_cache());
    if(!(livery_frame%30))livery_state("present",MEM32(0xD596A4),0);
    if(!(livery_frame%30))void_log("[livery-total] ns=%llu frame=%llu ticks=%llu arms=%llu bakes=%llu packs=%llu reads=%llu skips=%llu bake_ns=%llu pack_ns=%llu surface_reads=%llu",(unsigned long long)void_perf_now_ns(),(unsigned long long)livery_frame,(unsigned long long)livery_ticks,(unsigned long long)livery_arms,(unsigned long long)__atomic_load_n(&livery_bakes,__ATOMIC_RELAXED),(unsigned long long)__atomic_load_n(&livery_packs,__ATOMIC_RELAXED),(unsigned long long)livery_reads,(unsigned long long)livery_skips,(unsigned long long)__atomic_load_n(&livery_bake_ns,__ATOMIC_RELAXED),(unsigned long long)__atomic_load_n(&livery_pack_ns,__ATOMIC_RELAXED),(unsigned long long)__atomic_load_n(&livery_surface_reads,__ATOMIC_RELAXED));
}
