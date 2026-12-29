/* Single-threaded PC fixture. The runner inserts unmodified production bodies.
 * Guest contacts/timeline leaves and platform time are deterministic test doubles. */
typedef unsigned int uint32_t;
typedef int int32_t;
typedef unsigned long long uint64_t;
typedef long long int64_t;
typedef unsigned char uint8_t;
typedef long long time_t;
#define NULL ((void *)0)
#define API __declspec(dllexport)
#define atomic_load(p) (*(p))
#define atomic_store(p,v) (*(p)=(v))
#define atomic_load_explicit(p,o) (*(p))
#define atomic_store_explicit(p,v,o) (*(p)=(v))
static int exchange(int *p, int v) { int old=*p; *p=v; return old; }
#define atomic_exchange(p,v) exchange(p,v)
#define atomic_exchange_explicit(p,v,o) exchange(p,v)
void *memcpy(void *d, const void *s, unsigned long long n) {
    for (unsigned long long i=0;i<n;++i) ((char *)d)[i]=((const char *)s)[i];
    return d;
}
void *memset(void *d, int v, unsigned long long n) {
    for (unsigned long long i=0;i<n;++i) ((char *)d)[i]=(char)v;
    return d;
}
int _fltused;
static uint32_t memory[0xE00000/4];
#define ADDR(a) ((uint8_t *)memory+(uint32_t)(a))
#define MEM32(a) (*(uint32_t *)ADDR(a))
#define MEM8(a) (*ADDR(a))
#define MEMF(a) (*(float *)ADDR(a))
static uint32_t g_eax,g_ebx,g_ecx,g_edx,g_esi,g_edi,g_ebp,g_esp;
#define eax g_eax
#define ebx g_ebx
#define ecx g_ecx
#define edx g_edx
#define esi g_esi
#define edi g_edi
#define ebp g_ebp
#define esp g_esp
#define RECOMP_REGS_LOCALS
#define RECOMP_ENTER(a)
#define RECOMP_REGS_OUT()
#define RECOMP_FLAGS_OUT()
#define RECOMP_FLAGS_IN()
#define RECOMP_BACKEDGE()
#define RECOMP_CALL(f) do { PUSH32(esp,0); f(); } while(0)
#define PUSH32(s,v) do { uint32_t x=(v); (s)-=4; MEM32(s)=x; } while(0)
static uint32_t pop(uint32_t *s) { uint32_t v=MEM32(*s); *s+=4; return v; }
#define POP32_VAL(s) pop(&(s))
#define LO8(x) ((uint8_t)(x))
#define FK_NONE 0
#define FK_TEST 1
#define FK_CMP 2
#define FK_ADD 3
#define FK_NARROW(k,n) k
#define CMP_B(a,b) ((uint32_t)(a)<(uint32_t)(b))
#define CMP_BE(a,b) ((uint32_t)(a)<=(uint32_t)(b))
#define CMP_G(a,b) ((int32_t)(a)>(int32_t)(b))
#define CMP_GE(a,b) ((int32_t)(a)>=(int32_t)(b))
#define CMP_L(a,b) ((int32_t)(a)<(int32_t)(b))
#define CMP_LE(a,b) ((int32_t)(a)<=(int32_t)(b))
#define CMP_NE(a,b) ((a)!=(b))
#define CMP_EQ(a,b) ((a)==(b))
#define TEST_Z(a,b) (((a)&(b))==0)
#define TEST_NZ(a,b) (((a)&(b))!=0)
static uint32_t lift32_read(void *p,int n) { (void)n; return *(uint32_t *)p; }
static void lift32_divide(uint32_t *a,uint32_t *d,uint32_t v,int n,int s,uint32_t pc) {
    (void)n;(void)s;(void)pc; int32_t x=(int32_t)*a; *a=x/(int32_t)v; *d=x%(int32_t)v;
}
static int smooth_slowmo,smooth_picture,fractional_picture,slowmo_frame,replay_hold_frame;
static int slowmo_previous,clock_valid,have_saved_max_ticks,frame_step;
static uint64_t previous_present_ns,frame_index,slowmo_frames,remainder_scaled;
static uint64_t simulation_ticks,game_half_ticks,tick_clock,stat_previous_ns;
static unsigned present_ticks,frame_ticks,saved_max_ticks;
static int64_t tick_balance;
static int fps_lock,half_step;
static float step_scale;
static uint64_t fake_now;
static int target=60,active=1,retry_once,log_lines;
static int trace_fast;
static unsigned replay_trace_left;
static void replay_phase(const char *phase,uint32_t m,unsigned value) {(void)phase;(void)m;(void)value;}
static int fps_target=60,fast_epoch,fast_effective,fast_cadence,fast_grants,fast_step;
static void fast_present(int picture,int slowmo) {(void)picture;(void)slowmo;}
static int fast_clock_eligible(uint32_t ctrl) {(void)ctrl;return 0;}
static int fast_eligible(uint32_t ctrl) {(void)ctrl;return 0;}
static uint32_t fast_controller;
static uint32_t controller,final_ticks,fast_play_units,replay_batch_stack;
static uint64_t fast_frame_origin;
static void fractional_frame(unsigned ticks) {(void)ticks;}
struct timespec { time_t tv_sec; long tv_nsec; };
static int errno;
#define EINTR 4
static void pthread_mutex_lock(int *p) {(void)p;}
static void pthread_mutex_unlock(int *p) {(void)p;}
static int port_fps_target(void) {return target;}
static int port_fps_scheduler_active(void) {return active;}
static int local_race(void) {return 1;}
int void_net_session_active(void) {return 0;}
int ss_online_active(void) {return 0;}
static uint64_t void_perf_now_ns(void) {return fake_now;}
static int void_android_render_ready(void) {return 1;}
static int void_machine_is_owned(void) {return 0;}
static void void_blocking_begin(void) {}
static void void_blocking_end(void) {}
static void port_power_cheat_present(void) {}
void ss_boa_present(void) {}
static void fps_stats(uint64_t a,uint64_t b,unsigned c,int d) {(void)a;(void)b;(void)c;(void)d;}
static void void_log(const char *s,...) {(void)s;++log_lines;}
static int nanosleep(struct timespec *t,struct timespec *r) {
    (void)r;fake_now+=(uint64_t)t->tv_sec*1000000000+t->tv_nsec;
    if(retry_once) {retry_once=0;clock_valid=0;}
    return 0;
}
uint32_t ss_port_qa_value(int n) {(void)n;return 0x3F800000;}
static unsigned contacts,effects,recorded,timeline_ticks,call_count;
static void sub_005805E0(void) {++call_count; g_esp+=4;}
static void sub_00581750(void) {
    effects+=contacts;MEM32(g_ecx+0x51430)+=contacts;contacts=0;g_esp+=8;
}
static void sub_005800C0(void) {timeline_ticks+=MEM32(g_esp+4);g_esp+=12;}
static void sub_0057FDD0(void) {g_esp+=4;}
static void sub_007ACBD0(void) {g_esp+=8;}
static void sub_00A1FF60(void) {timeline_ticks+=MEM32(g_esp+4);g_esp+=12;}
/* PRODUCTION */
static void replay_leaf(void) {g_eax=1;g_esp+=8;}
static void request_leaf(void) {sub_007BBEC0();}
API void reset(int cap,int enabled) {
    memset(memory,0,sizeof memory);memset(timelines,0,sizeof timelines);
    target=cap;smooth_slowmo=enabled;fake_now=1000000000;previous_present_ns=fake_now;
    clock_valid=1;tick_balance=500000000;simulation_ticks=game_half_ticks=0;
    smooth_picture=fractional_picture=replay_hold_frame=slowmo_frame=0;
    contacts=effects=recorded=timeline_ticks=call_count=log_lines=0;
    half_step=1;step_scale=0.5f;active=1;retry_once=0;
    MEM32(0xD621A4)=1;MEM32(0x2000+0x100)=0;
    g_ecx=0x2000;g_esp=0x1000;ss_fps_replay(replay_leaf);
    log_lines=0;
}
API unsigned picture(unsigned ns,int slow,int replay) {
    fake_now+=ns;slowmo_frame=slow;
    if(replay) {
        g_ecx=0x2000;g_esp=0x1000;
        MEM32(g_ecx+0x100)=1;MEM32(g_ecx+0x108)=1;
        ss_fps_replay(replay_leaf);
    }
    port_fps_present();return present_ticks;
}
API unsigned logs(void) {return log_lines;}
API void quarter_mode(void) {step_scale=0.25f;}
API unsigned request(unsigned ticks,unsigned cap,unsigned first) {
    g_ecx=0x2000;g_esp=0x1000;MEM32(g_esp+4)=ticks;
    MEM32(g_ecx+0x128)=360;MEM32(g_ecx+0x124)=first;
    MEM32(g_ecx+0x120)=360;MEM32(g_ecx+0x11C)=0x4000;
    for(unsigned i=0;i<360;++i) {
        unsigned rate=cap>60?cap:60;
        unsigned grant=(i+1)*rate/cap-i*rate/cap;
        if(i%31==0) grant+=3; /* dropped pictures */
        MEM32(0x4000+i*12+8)=grant;
    }
    REQUEST_DISPATCH(request_leaf);
    return g_eax;
}
API unsigned contact_update(unsigned c) {
    contacts=c;g_ecx=0x2000;g_esp=0x1000;MEM32(g_esp+4)=1;
    ss_fps_timeline(sub_00581E00);
    recorded+=MEM32(0x2000+0x51430);
    return effects | (recorded<<8) | ((g_esp-0x1000)<<16);
}
API unsigned fifth_update(unsigned ticks) {
    g_ecx=0x80000;g_esp=0x1000;MEM32(g_esp+4)=ticks;
    MEM32(g_ecx+0xC)=1;MEM32(g_ecx+0x10)=0x81000;MEM32(0x81004)=0x82000;
    FIFTH_DISPATCH(sub_00582220);
    return timeline_ticks | ((g_esp-0x1000)<<16);
}
API unsigned retry_picture(void) {
    smooth_picture=fractional_picture=1;tick_balance=0;retry_once=1;
    port_fps_present();return present_ticks;
}
API unsigned leave_race(void) {
    active=0;smooth_picture=0;fractional_picture=1;
    port_fps_present();return fractional_picture;
}
