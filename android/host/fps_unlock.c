#include "host.h"
#include "ss_online.h"
#include "fps_time.h"
#include <jni.h>
#include <stdatomic.h>
#include <stdint.h>
#include <pthread.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <errno.h>
#include <math.h>

extern int void_machine_is_owned(void);

static atomic_int fps_target = 30;
static atomic_int host_ticks;
static pthread_mutex_t fps_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t previous_present_ns;
static uint64_t frame_index;
static uint32_t saved_max_ticks;
static atomic_int have_saved_max_ticks;
static uint64_t remainder_scaled; /* normalized sub-tick phase (whole debt lives in tick_balance) */
static int64_t tick_balance; /* signed ns * 60 credit, including a half-tick rounding phase */
static uint64_t simulation_ticks;
static unsigned present_ticks;
static int clock_valid;
/* Set by the lifted race tick consumer 0x4B5080 when its single-player
 * crash-cam / HUD slow-down path forces one tick per frame. Stock slow-mo is
 * that one tick per 30 Hz frame (0.5x); at a higher frame rate the same rule
 * would run slow-mo at fps/60, so slow-mo frames are paced at >= 2 ticks. */
static atomic_int slowmo_frame;
static atomic_int replay_hold_frame;
static int slowmo_previous;
static uint64_t slowmo_frames;

static atomic_int smooth_slowmo, smooth_picture, fractional_picture;
static _Thread_local uint32_t controller;
static _Thread_local float step_scale = 1.0f;
static _Thread_local int half_step;
static _Thread_local unsigned final_ticks;
static uint64_t game_half_ticks;
static float counter_phase[2];
static void fractional_frame(unsigned ticks);
extern int void_net_session_active(void);

static int local_race(void)
{
    uint32_t mode = MEM32(0xD584B8);
    return mode && void_vm_readable(mode + 8, 4) && MEM32(mode + 8) != 2 &&
           MEM32(mode + 8) != 3 && MEM32(0xD621A4) == 1 && !void_net_session_active() && !ss_online_active();
}

float ss_fps_step_scale(void) { return (void_net_session_active() || ss_online_active()) ? 1.0f : step_scale; }

JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeSlowMotion60(JNIEnv *env, jclass type, jboolean on)
{
    (void)env; (void)type;
    atomic_store(&smooth_slowmo, !!on);
    void_log("[fps] slow_motion_60=%d", !!on);
}

void port_fps_slowmo_mark(void)
{
    atomic_store_explicit(&slowmo_frame, 1, memory_order_relaxed);
    uint32_t manager = MEM32(0xD644F4);
    half_step = controller && atomic_load(&smooth_slowmo) && local_race() &&
                !MEM8(controller + 0x1A745) && !(manager && MEM32(manager + 0x100));
    if (half_step) {
        unsigned n = port_fps_scheduler_active() && present_ticks ? present_ticks : 2;
        step_scale = ss_fps_half_scale(n, 1, 1, 0, 0);
        atomic_store(&smooth_picture, 1);
    }
}

/* Diagnostics: race tick consumer 0x4B5080 argument vs. final tick count
 * (after its slow-mo / 0xD644C8 overrides), summed per second against the
 * ticks the > 30 scheduler granted. */
static atomic_uint race_arg_current, race_calls, race_arg_sum, race_final_sum;
static atomic_uint race_overridden, race_d644;
static uint64_t stat_start_ns;
static unsigned stat_frames, stat_granted, stat_slowmo, stat_max_ms;
/* gen 34 diag: race frames by final tick count (1..4+) x Present-to-Present time
 * (<=34, 35-50, 51-67, >67 ms), logged every 10 s as "fps: hist". */
static atomic_uint race_final_frame;
static atomic_uint race_frames;
unsigned port_fps_race_frames(void) { return atomic_load_explicit(&race_frames, memory_order_relaxed); }
static unsigned hist[4][4], hist_seconds;
/* gen 34: cAIPlayer::Update (0x51AA10) entries / gated skips per second. The stock game calls it once
 * per frame per car, so at frame limits <= 30 the AI gate stays off (stock rate); SS_HOST_AI_GATE=1
 * (userdata host-ai=1) turns it on there too (measured: 4 skips/s of 215 calls/s, no gain). */
static atomic_uint ai_calls, ai_skips;
static atomic_int ai_gate_low;

void port_fps_race_arg(uint32_t ticks)
{
    atomic_store_explicit(&race_arg_current, ticks, memory_order_relaxed);
}

void port_fps_race_final(uint32_t ticks)
{
    final_ticks = ticks;
    atomic_store(&fractional_picture, half_step);
    if (half_step) fractional_frame(ticks);
    uint32_t arg = atomic_load_explicit(&race_arg_current, memory_order_relaxed);
    atomic_fetch_add_explicit(&race_calls, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&race_frames, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&race_arg_sum, arg, memory_order_relaxed);
    atomic_fetch_add_explicit(&race_final_sum, ticks, memory_order_relaxed);
    atomic_store_explicit(&race_final_frame, ticks ? ticks : 1u, memory_order_relaxed);
    if (ticks != arg) atomic_fetch_add_explicit(&race_overridden, 1, memory_order_relaxed);
    if (MEM32(0xD644C8) & 0xFFu) atomic_fetch_add_explicit(&race_d644, 1, memory_order_relaxed);
}
struct ai_phase { uint32_t car, eax; uint64_t last_seen; unsigned valid; uint64_t last_update; uint64_t game_update; };
static struct ai_phase cars[256];
static _Thread_local struct ai_phase *result_entry;

int port_fps_scheduler_active(void);

static void set_mode(int target, int host)
{
    pthread_mutex_lock(&fps_lock);
    if (target == 30 && !host && atomic_load_explicit(&have_saved_max_ticks, memory_order_acquire)) {
        pthread_mutex_unlock(&fps_lock);
        /* Restore while still in 60 mode and under the guest-machine lock. */
        int owned = void_machine_is_owned();
        if (!owned) void_machine_enter();
        pthread_mutex_lock(&fps_lock);
        if (atomic_load_explicit(&have_saved_max_ticks, memory_order_relaxed)) {
            MEM32(0xD156BC) = saved_max_ticks;
            MEM32(0xD67A84) = 0;
            MEM32(0xD67A80) = 0;
            atomic_store_explicit(&have_saved_max_ticks, 0, memory_order_release);
        }
        previous_present_ns = 0;
        tick_balance = 500000000;
        clock_valid = 0;
        memset(cars, 0, sizeof cars);
        atomic_store_explicit(&fps_target, target, memory_order_relaxed);
        atomic_store_explicit(&host_ticks, host, memory_order_relaxed);
        pthread_mutex_unlock(&fps_lock);
        if (!owned) void_machine_leave();
        return;
    }
    if (port_fps_scheduler_active() != (target > 30 || host)) {
        previous_present_ns = 0;
        tick_balance = 500000000;
        clock_valid = 0;
        memset(cars, 0, sizeof cars);
    }
    atomic_store_explicit(&fps_target, target, memory_order_relaxed);
    atomic_store_explicit(&host_ticks, host, memory_order_relaxed);
    pthread_mutex_unlock(&fps_lock);
}

static atomic_int steps_off;                /* SS_FPS_STEPS=0 (userdata fps-steps=0): the per-frame wrappers below do nothing */
int port_fps_target(void);
/* Frame limits above 30 (40/45/50/60) run the 60 Hz tick scheduler: each Present carries 1..4 ticks by elapsed time. */
void port_fps_set_target(int fps) { set_mode(fps == 40 || fps == 45 || fps == 50 || fps == 60 ? fps : 30, atomic_load(&host_ticks)); }
void port_fps_set_host_ticks(int enabled)
{
    const char *smooth = getenv("SS_SLOW_MOTION_60");
    if (smooth) atomic_store(&smooth_slowmo, !strcmp(smooth, "1"));
    const char *gate = getenv("SS_HOST_AI_GATE");
    atomic_store(&ai_gate_low, gate && !strcmp(gate, "1"));
    const char *steps = getenv("SS_FPS_STEPS");
    atomic_store(&steps_off, steps && !strcmp(steps, "0"));
    set_mode(port_fps_target(), !!enabled);
}
int port_fps_scheduler_active(void) { return port_fps_target() > 30 || atomic_load(&host_ticks); }
static int ai_gate_active(void)
{
    return half_step || port_fps_target() > 30 || (atomic_load(&host_ticks) && atomic_load_explicit(&ai_gate_low, memory_order_relaxed));
}

int port_fps_target(void)
{
    int fps = atomic_load_explicit(&fps_target, memory_order_relaxed);
    return ss_online_active() && fps > 60 ? 60 : fps;
}

/* Per-second diagnostics (with the fps lock held); n = 0 at the stock 30 path. */
static uint64_t stat_previous_ns;
static void fps_stats(uint64_t now, uint64_t elapsed, unsigned n, int slowmo)
{
    uint64_t frame_ms = elapsed / 1000000ull;
    if (!stat_start_ns) stat_start_ns = now;
#if SS_PARALLEL_GUEST_BUILD
    static uint64_t wake_dump_previous;
    if (!wake_dump_previous) wake_dump_previous = now;
    if (now - wake_dump_previous >= 5000000000ull) {
        extern void void_wake_one_dump(void);
        wake_dump_previous = now;
        void_wake_one_dump();
    }
#endif
#if SS_PARALLEL_GUEST_BUILD
    static unsigned trace_frames;
    if (++trace_frames == 300) {
        extern void void_trace_dump(void);
        extern void void_wait_trace_dump(void);
        trace_frames = 0; void_trace_dump(); void_wait_trace_dump();
        extern void void_thread_trace_dump(void);
        void_thread_trace_dump();
    }
#endif
    ++stat_frames;
    stat_granted += n;
    stat_slowmo += slowmo ? 1u : 0u;
    if (frame_ms > stat_max_ms) stat_max_ms = (unsigned)frame_ms;
    unsigned frame_ticks = atomic_exchange_explicit(&race_final_frame, 0, memory_order_relaxed);
    if (frame_ticks && elapsed) {
        unsigned ti = frame_ticks > 4 ? 3u : frame_ticks - 1u;
        unsigned bi = frame_ms <= 34 ? 0u : frame_ms <= 50 ? 1u : frame_ms <= 67 ? 2u : 3u;
        ++hist[ti][bi];
    }
    if (now - stat_start_ns >= 1000000000ull) {
        if (++hist_seconds >= 10) {
            void_log("fps: hist t1 %u/%u/%u/%u t2 %u/%u/%u/%u t3 %u/%u/%u/%u t4+ %u/%u/%u/%u\n",
                     hist[0][0], hist[0][1], hist[0][2], hist[0][3], hist[1][0], hist[1][1], hist[1][2], hist[1][3],
                     hist[2][0], hist[2][1], hist[2][2], hist[2][3], hist[3][0], hist[3][1], hist[3][2], hist[3][3]);
            memset(hist, 0, sizeof hist);
            hist_seconds = 0;
        }
        unsigned calls = atomic_exchange_explicit(&race_calls, 0, memory_order_relaxed);
        unsigned arg = atomic_exchange_explicit(&race_arg_sum, 0, memory_order_relaxed);
        unsigned fin = atomic_exchange_explicit(&race_final_sum, 0, memory_order_relaxed);
        unsigned over = atomic_exchange_explicit(&race_overridden, 0, memory_order_relaxed);
        unsigned d644 = atomic_exchange_explicit(&race_d644, 0, memory_order_relaxed);
        unsigned aic = atomic_exchange_explicit(&ai_calls, 0, memory_order_relaxed);
        unsigned ais = atomic_exchange_explicit(&ai_skips, 0, memory_order_relaxed);
        if (calls)
            void_log("fps: race %.3f s frames %u max %u ms granted %u race calls %u arg %u final %u overridden %u d644 %u slowmo %u ai %u skip %u\n",
                     (double)(now - stat_start_ns) / 1e9, stat_frames, stat_max_ms, stat_granted, calls, arg, fin,
                     over, d644, stat_slowmo, aic, ais);
        stat_start_ns = now;
        stat_frames = stat_granted = stat_slowmo = stat_max_ms = 0;
    }
}

/* The frame being processed, for the per-frame wrappers at the end of this file. */
static atomic_uint frame_ticks = 4;
static atomic_int frame_step = 1;        /* 1: this frame ends a pair of ticks */
static atomic_ullong tick_clock;         /* half ticks; the audio thread reads it too */

static void fractional_frame(unsigned ticks)
{
    unsigned units = (unsigned)(ticks * step_scale * 2.0f);
    uint64_t before = game_half_ticks;
    game_half_ticks += units;
    atomic_store(&frame_ticks, units);
    atomic_store(&frame_step, before / 4 != game_half_ticks / 4);
    atomic_store(&tick_clock, game_half_ticks);
}

/* Called after the guest thread's already-paced Present, with the machine held. */
void port_fps_present(void)
{
    extern void ss_boa_present(void);
    ss_boa_present();
    port_power_cheat_present();
    int slowmo = atomic_exchange_explicit(&slowmo_frame, 0, memory_order_relaxed);
    int smooth = atomic_exchange(&smooth_picture, 0);
    int replay_hold = atomic_exchange(&replay_hold_frame, 0);
    if (!smooth) atomic_store(&fractional_picture, 0);
    pthread_mutex_lock(&fps_lock);
    ++frame_index;
retry:
    if (!port_fps_scheduler_active()) {
        previous_present_ns = 0;
        atomic_store(&replay_hold_frame, 0);
        if (slowmo != slowmo_previous) {
            if (slowmo) void_log("fps: slow-mo on (frame %llu, stock path)\n", (unsigned long long)frame_index);
            else void_log("fps: slow-mo off after %llu frames (stock path)\n", (unsigned long long)slowmo_frames);
            slowmo_previous = slowmo;
            slowmo_frames = 0;
        }
        if (slowmo) ++slowmo_frames;
        uint64_t stock_now = void_perf_now_ns();
        fps_stats(stock_now, stat_previous_ns && stock_now >= stat_previous_ns ? stock_now - stat_previous_ns : 0, 0, slowmo);
        stat_previous_ns = stock_now;
        pthread_mutex_unlock(&fps_lock);
        return;
    }
    if (slowmo != slowmo_previous) {
        if (slowmo) void_log("fps: slow-mo on (frame %llu)\n", (unsigned long long)frame_index);
        else void_log("fps: slow-mo off after %llu frames\n", (unsigned long long)slowmo_frames);
        slowmo_previous = slowmo;
        slowmo_frames = 0;
    }
    if (slowmo) ++slowmo_frames;
    /* Mandatory ticks for this Present: 1, or 2 (stock 30 Hz cadence) in slow-mo. */
    const int64_t mandatory = ((slowmo && !smooth) || replay_hold) ? 2000000000ll : 1000000000ll;
    while (!void_android_render_ready()) {
        previous_present_ns = 0;
        clock_valid = 0;
        tick_balance = 500000000;
        pthread_mutex_unlock(&fps_lock);
        int release = void_machine_is_owned();
        if (release) void_blocking_begin();
        extern int void_android_background_wait(unsigned);
        if (!void_android_background_wait(0)) {
            struct timespec delay = { 0, 10000000 };
            while (nanosleep(&delay, &delay) && errno == EINTR) {}
        }
        if (release) void_blocking_end();
        pthread_mutex_lock(&fps_lock);
    }
    uint64_t now = void_perf_now_ns();
    uint64_t elapsed = clock_valid && now >= previous_present_ns ? now - previous_present_ns : 0;
    previous_present_ns = now;
    clock_valid = 1;
    tick_balance += (int64_t)(elapsed > 1000000000ull ? 1000000000ull : elapsed) * 60;
    /* The mandatory ticks may borrow at most half a tick (the rounding phase).
     * Only a producer faster than the mandatory cadence exhausts that
     * allowance; wait without holding the machine. */
    while (tick_balance < mandatory - 500000000) {
        uint64_t wait_ns = (uint64_t)(mandatory - 500000000 - tick_balance + 59) / 60;
        struct timespec delay = { (time_t)(wait_ns / 1000000000ull), (long)(wait_ns % 1000000000ull) };
        pthread_mutex_unlock(&fps_lock);
        int release = void_machine_is_owned();
        if (release) void_blocking_begin();
        while (nanosleep(&delay, &delay) && errno == EINTR) {}
        if (release) void_blocking_end();
        pthread_mutex_lock(&fps_lock);
        now = void_perf_now_ns();
        if (!clock_valid || !void_android_render_ready() || !port_fps_scheduler_active()) goto retry;
        elapsed = now >= previous_present_ns ? now - previous_present_ns : 0;
        previous_present_ns = now;
        tick_balance += (int64_t)(elapsed > 1000000000ull ? 1000000000ull : elapsed) * 60;
    }
    long long credit = tick_balance;
    unsigned n = ss_fps_take_credits(&credit, (unsigned)(mandatory / 1000000000ll));
    tick_balance = credit;
    remainder_scaled = (uint64_t)((tick_balance % 1000000000ll + 1000000000ll) % 1000000000ll);
    simulation_ticks += n;
    present_ticks = n;
    if (!smooth) {
        atomic_store_explicit(&frame_ticks, n * 2, memory_order_relaxed);
        atomic_store_explicit(&frame_step, n >= 2 || !(simulation_ticks & 1), memory_order_relaxed);
        game_half_ticks += n * 2;
        atomic_store_explicit(&tick_clock, game_half_ticks, memory_order_relaxed);
    }
    fps_stats(now, stat_previous_ns && now >= stat_previous_ns ? now - stat_previous_ns : 0, n, slowmo);
    stat_previous_ns = now;
    if (!atomic_load_explicit(&have_saved_max_ticks, memory_order_relaxed)) {
        saved_max_ticks = MEM32(0xD156BC);
        atomic_store_explicit(&have_saved_max_ticks, 1, memory_order_release);
    }
    MEM32(0xD156BC) = n;
    float quantum = *(float *)ADDR(0xBA0C14);
    float *accumulator = (float *)ADDR(0xD67A84);
    float minimum = quantum * (float)((n + 1) / 2);
    if (!(*accumulator >= minimum)) *accumulator = minimum;
    /* The stock early-wait path normally clears this; top-up bypasses it. */
    MEM32(0xD67A80) = 0;
    pthread_mutex_unlock(&fps_lock);
}

int port_fps_skip_ai(uint32_t car, uint32_t *result)
{
    result_entry = NULL;
    if (!car) return 0;
    atomic_fetch_add_explicit(&ai_calls, 1, memory_order_relaxed);
    pthread_mutex_lock(&fps_lock);
    if (!ai_gate_active()) { pthread_mutex_unlock(&fps_lock); return 0; }
    uint32_t a = 0, b = 0, c = 0, section = 0;
    if (car <= UINT32_MAX - 0x18 && void_vm_readable(car + 0x18, 4)) a = MEM32(car + 0x18);
    if (a && void_vm_readable(a, 4)) b = MEM32(a);
    if (b && b <= UINT32_MAX - 0x28 && void_vm_readable(b + 0x28, 4)) c = MEM32(b + 0x28);
    if (c && c <= UINT32_MAX - 0x54 && void_vm_readable(c + 0x54, 4)) section = MEM32(c + 0x54);
    unsigned start = (car * 2654435761u) >> 24;
    struct ai_phase *entry = 0, *free_slot = 0, *oldest = 0;
    for (unsigned i = 0; i < 256; ++i) {
        struct ai_phase *p = &cars[(start + i) & 255];
        if (p->car == car) { entry = p; break; }
        if (!p->car && !free_slot) free_slot = p;
        if (p->car && (!oldest || p->last_seen < oldest->last_seen)) oldest = p;
    }
    if (!section) {
        if (entry) memset(entry, 0, sizeof *entry);
        pthread_mutex_unlock(&fps_lock);
        return 0;
    }
    if (!entry || frame_index - entry->last_seen > 2) {
        if (!entry) entry = free_slot ? free_slot : oldest;
        *entry = (struct ai_phase){ .car = car, .last_seen = frame_index,
                                   .last_update = frame_index, .game_update = game_half_ticks };
        result_entry = entry;
        pthread_mutex_unlock(&fps_lock);
        return 0;
    }
    entry->last_seen = frame_index;
    unsigned parity = (car * 2654435761u) >> 31;
    int phase_skip = half_step ? !ss_fps_ai_due(game_half_ticks, entry->game_update) :
                     present_ticks < 2 && ((simulation_ticks + parity) & 1) == 1;
    if (entry->valid && (entry->last_update == frame_index || phase_skip)) {
        atomic_fetch_add_explicit(&ai_skips, 1, memory_order_relaxed);
        *result = entry->eax;
        pthread_mutex_unlock(&fps_lock);
        return 1;
    }
    entry->last_update = frame_index;
    entry->game_update = game_half_ticks;
    result_entry = entry;
    pthread_mutex_unlock(&fps_lock);
    return 0;
}

void port_fps_ai_result(uint32_t car, uint32_t result)
{
    pthread_mutex_lock(&fps_lock);
    if (!ai_gate_active()) { pthread_mutex_unlock(&fps_lock); return; }
    if (result_entry && car && result_entry->car == car) {
        result_entry->eax = result;
        result_entry->valid = 1;
    }
    result_entry = NULL;
    pthread_mutex_unlock(&fps_lock);
}

void port_fps_rebase(void)
{
    pthread_mutex_lock(&fps_lock);
    previous_present_ns = void_perf_now_ns();
    clock_valid = 1;
    tick_balance = 500000000;
    remainder_scaled = 0;
    pthread_mutex_unlock(&fps_lock);
}

void port_fps_ai_reset(uint32_t car)
{
    pthread_mutex_lock(&fps_lock);
    unsigned start = (car * 2654435761u) >> 24;
    for (unsigned i = 0; i < 256; ++i) {
        struct ai_phase *p = &cars[(start + i) & 255];
        if (p->car == car) { memset(p, 0, sizeof *p); break; }
    }
    pthread_mutex_unlock(&fps_lock);
}

/* ---- Per-frame game logic above 30 FPS ---------------------------------------------------------------------------
 * The game advances nearly everything by ticks or by dt, but a few places count FRAMES, that is stock 30 Hz frames of
 * 2 ticks. Above 30 a frame has 1 tick, and they ran up to twice as fast. NATIVE_KERNELS in tools/build_android.py puts
 * the entries below in front of the lifted functions:
 *   - counters and ramps take one step per 2 ticks (the rhythm of the AI gate);
 *   - smoothing x += (target - x) * k and distances per frame are scaled by ticks / 2.
 * At frame limit 30 every entry only calls the lifted function, so 30 stays bit for bit as it was. */
static int above30(void) { return (port_fps_target() > 30 || atomic_load(&fractional_picture)) && !atomic_load_explicit(&steps_off, memory_order_relaxed); }
int port_fps_step30(void) { return !above30() || atomic_load_explicit(&frame_step, memory_order_relaxed); }
float port_fps_frame_scale(void)
{
    return above30() ? (float)atomic_load_explicit(&frame_ticks, memory_order_relaxed) * 0.25f : 1.0f;
}
/* Smoothing factor of one stock frame -> of this frame: two frames of one tick give the same as one frame of two. */
float port_fps_blend(float k)
{
    float scale = port_fps_frame_scale();
    return scale == 1.0f || !(k > 0.0f) || !(k < 1.0f) ? k : 1.0f - powf(1.0f - k, scale);
}

/* 0x4CD6C0, rumble: timers whose tweak names say "Duration, frames" and a 0.9/0.1 filter, for up to 16 players. The
 * function also reads contacts that live for one frame, so it always runs; between two steps only its countdowns and
 * the filter are taken back. */
void ss_fps_rumble(void (*lifted)(void))
{
    static const struct { uint8_t timer, level; } timers[] = {
        { 64, 0 }, { 68, 0 }, { 128, 124 }, { 140, 136 }, { 148, 144 }, { 156, 152 }, { 160, 0 } };
    enum { PLAYERS = 16, STRIDE = 168, TIMERS = sizeof timers / sizeof timers[0] };
    if (port_fps_step30()) { lifted(); return; }
    uint32_t base = MEM32(g_esp + 44);                       /* 11th argument (cdecl) */
    int32_t left[PLAYERS][TIMERS];
    uint32_t level[PLAYERS][TIMERS], filter[PLAYERS];
    for (unsigned p = 0; p < PLAYERS; ++p) {
        uint32_t s = base + p * STRIDE;
        filter[p] = MEM32(s + 48);
        for (unsigned t = 0; t < TIMERS; ++t) {
            left[p][t] = (int32_t)MEM32(s + timers[t].timer);
            level[p][t] = timers[t].level ? MEM32(s + timers[t].level) : 0;
        }
    }
    lifted();
    for (unsigned p = 0; p < PLAYERS; ++p) {
        uint32_t s = base + p * STRIDE;
        MEM32(s + 48) = filter[p];
        for (unsigned t = 0; t < TIMERS; ++t) {
            if (left[p][t] <= 0 || (int32_t)MEM32(s + timers[t].timer) != left[p][t] - 1) continue;
            MEM32(s + timers[t].timer) = (uint32_t)left[p][t];
            if (timers[t].level) MEM32(s + timers[t].level) = level[p][t];
        }
    }
}

/* 0x543620, power-play icons: the fade-in +23348 speeds up by 0.01 per frame (+23352); its pulse already uses dt. */
void ss_fps_icon_glow(void (*lifted)(void))
{
    if (port_fps_step30()) { lifted(); return; }
    uint32_t icons = g_ecx;
    float level = MEMF(icons + 23348), speed = MEMF(icons + 23352);
    lifted();
    float moved = MEMF(icons + 23348);
    MEMF(icons + 23348) = level;
    MEMF(icons + 23352) = speed;
    MEMF(icons + 23368) = moved != 0.0f ? MEMF(icons + 23368) * (level / moved) : 0.0f;
}

/* 0x48EF00, low-resolution render pass: +208 goes from 0.5 to 1 by 0.05 per frame; a non-zero argument restarts it. */
void ss_fps_lowres_ramp(void (*lifted)(void))
{
    uint32_t pass = g_ecx;
    if (port_fps_step30() || MEM8(g_esp + 4)) { lifted(); return; }
    uint32_t level = MEM32(pass + 208);
    lifted();
    MEM32(pass + 208) = level;
}

/* 0xAE1140, tone mapper: "Exposure Speed", the share of the new brightness the picture takes over per frame. */
void ss_fps_exposure(void (*lifted)(void))
{
    MEMF(g_esp + 4) = port_fps_blend(MEMF(g_esp + 4));
    lifted();
}

/* 0x84B1A0, smoke and dust of one wheel: after a slide the strength +232 of its emitters (count +16, list +32) falls by
 * 5 % per frame. The function overwrites the strength on every path, by the fall or by a new value, so between two steps
 * the fall is cancelled in advance. */
void ss_fps_wheel_effects(void (*lifted)(void))
{
    if (!port_fps_step30()) {
        uint32_t wheel = g_ecx, count = MEM32(wheel + 16);
        for (uint32_t i = 0; i < count && i < (3216 - 32) / 4; ++i) MEMF(MEM32(wheel + 32 + 4 * i) + 232) /= 0.95f;
    }
    lifted();
}

/* 0x4EA520, the helicopter of Air Strike and Air Revenge. Its speed is a distance per frame, and speed and height are
 * smoothed per frame with the parameters +10672 and +10568. 0x4E98B0 walks the distance along the track in 0x4E83C0;
 * other callers use that for fixed look-ahead distances, so only this one call is scaled. */
static _Thread_local int helicopter_walk;
static void helicopter_smoothing(uint32_t component, uint32_t offset, void (*lifted)(void))
{
    uint32_t owner = MEM32(component + 4), k = 0;
    if (owner && void_vm_readable(owner + 416, 4)) k = MEM32(owner + 416);
    if (!k || !void_vm_readable(k + offset, 4)) { lifted(); return; }
    k += offset;
    uint32_t stock = MEM32(k);
    MEMF(k) = port_fps_blend(MEMF(k));
    lifted();
    MEM32(k) = stock;
}
void ss_fps_helicopter(void (*lifted)(void))
{
    if (port_fps_frame_scale() == 1.0f) { lifted(); return; }
    helicopter_smoothing(g_ecx, 10568, lifted);
}
void ss_fps_helicopter_move(void (*lifted)(void))
{
    if (port_fps_frame_scale() == 1.0f) { lifted(); return; }
    helicopter_walk = 1;
    helicopter_smoothing(g_ecx, 10672, lifted);
    helicopter_walk = 0;
}
void ss_fps_track_walk(void (*lifted)(void))
{
    if (helicopter_walk) {
        helicopter_walk = 0;
        MEMF(g_esp + 4) *= port_fps_frame_scale();
    }
    lifted();
}

/* 0x474220, vehicle selection: the stick turns the car by 0.05 per frame at full deflection (+520). */
void ss_fps_turntable(void (*lifted)(void))
{
    float scale = port_fps_frame_scale();
    uint32_t screen = g_ecx, before = MEM32(screen + 520);
    lifted();
    if (scale == 1.0f || MEM32(screen + 520) == before) return;
    float angle;
    memcpy(&angle, &before, 4);
    MEMF(screen + 520) = angle + (MEMF(screen + 520) - angle) * scale;
}

/* 0x83F620, scrape sound of a car (audio thread): level = (level + speed) * 0.75 per update, with the level at +588 and the
 * contact speed at +148 of the argument. That is smoothing towards 3 * speed, so it can be done for a part of a frame. */
void ss_fps_scrape(void (*lifted)(void))
{
    float scale = port_fps_frame_scale();
    if (scale == 1.0f) { lifted(); return; }
    uint32_t sound = g_ecx;
    float level = MEMF(sound + 588), target = 3.0f * MEMF(MEM32(g_esp + 4) + 148);
    lifted();
    MEMF(sound + 588) = target + (level - target) * powf(0.75f, scale);
}

/* 0x857630, engine sound of one car (audio thread): its filters and 10-entry history count updates, and a timer of its
 * own measures the time between them. One update per pair of ticks, as at 30. */
void ss_fps_engine_sound(void (*lifted)(void))
{
    static _Thread_local struct { uint32_t engine; uint64_t pair; } seen[64];
    if (above30()) {
        uint32_t engine = g_ecx;
        uint64_t pair = atomic_load_explicit(&tick_clock, memory_order_relaxed) / 4;
        unsigned slot = (engine * 2654435761u) >> 26;
        if (seen[slot].engine == engine && seen[slot].pair == pair) {
            g_esp += 16;                                     /* return address and 3 arguments (ret 0xC) */
            return;
        }
        seen[slot].engine = engine;
        seen[slot].pair = pair;
    }
    lifted();
}


/* Method from back-on-air (xenophobentx, MIT), patch.cpp: measured hold.
 * One line at playback start, then at most once per second or at shot end. */
void ss_fps_replay(void (*lifted)(void))
{
    static uint32_t previous_manager;
    static int was_playing, was_slow, hold;
    static uint64_t start;
    static unsigned ticks, updates;
    static double game_seconds;
    uint32_t manager = g_ecx;
    uint64_t now = void_perf_now_ns();
    int playing = MEM32(manager + 0x100) != 0;
    int slow = playing && MEM32(manager + 0x108);
    if (playing && (!was_playing || manager != previous_manager))
        void_log("[fps] rewind start count=%u capacity=%u slow=%u", MEM32(manager + 0x128),
                 MEM32(manager + 0x120), MEM32(manager + 0x108));
    if (manager != previous_manager || slow != was_slow) {
        if (was_slow && start && now > start && updates)
            void_log("[fps] replay end game/wall=%.3f ticks=%u updates=%u hold=%d",
                     game_seconds / ((now - start) / 1e9), ticks, updates, hold);
        start = now; ticks = updates = 0; game_seconds = 0; hold = 0;
    }
    previous_manager = manager; was_playing = playing; was_slow = slow;
    lifted();
    if (!slow) return;
    extern uint32_t ss_port_qa_value(int);
    uint32_t bits = ss_port_qa_value(3);
    float scale;
    memcpy(&scale, &bits, sizeof scale);
    ticks += g_eax; ++updates;
    game_seconds += g_eax * (double)scale / 60.0;
    if (now > start && now - start >= 250000000ull && !hold) {
        double rate = game_seconds / ((now - start) / 1e9);
        extern int void_net_session_active(void);
        /* An existing 0.5x path must never acquire a second hold. */
        if (atomic_load(&smooth_slowmo) && port_fps_target() == 60 && ss_fps_replay_fast(rate) &&
            MEM32(0xD621A4) == 1 && !void_net_session_active() && !ss_online_active()) {
            hold = 1;
            void_log("[fps] replay measured game/wall=%.3f: hold enabled", rate);
        }
    }
    if (!atomic_load(&smooth_slowmo) || port_fps_target() != 60 || !local_race()) hold = 0;
    if (hold) atomic_store(&replay_hold_frame, 1);
    if (now - start >= 1000000000ull) {
        void_log("[fps] replay game/wall=%.3f ticks=%u updates=%u playing=%u slow=%u hold=%d",
                 game_seconds / ((now - start) / 1e9), ticks, updates,
                 MEM32(manager + 0x100), MEM32(manager + 0x108), hold);
        start = now; ticks = updates = 0; game_seconds = 0;
    }
}

/* Method from back-on-air (xenophobentx, MIT), patch.cpp (02f2ede5ff9f).
 * Scale only within the controller; the read-side QA adapter composes cheats. */
void ss_fps_controller(void (*lifted)(void))
{
    uint32_t saved = controller;
    atomic_store(&smooth_picture, 0);
    controller = g_ecx; half_step = 0; step_scale = 1.0f; final_ticks = 0;
    lifted();
    if (half_step)
        MEMF(controller + 0x1A740) -= final_ticks * (1.0f - step_scale) / 60.0f;
    half_step = 0; step_scale = 1.0f; controller = saved;
}

struct timeline_phase { uint32_t manager; float remainder; };
static struct timeline_phase timelines[64];

void ss_fps_start(void (*lifted)(void))
{
    memset(timelines, 0, sizeof timelines);
    memset(counter_phase, 0, sizeof counter_phase);
    lifted();
}

/* Timelines consume whole 1/60 s frames, not physics half steps. */
void ss_fps_timeline(void (*lifted)(void))
{
    if (!half_step) { lifted(); return; }
    int32_t ticks = (int32_t)MEM32(g_esp + 4);
    if (ticks <= 0) { lifted(); return; }
    struct timeline_phase *entry = NULL;
    for (unsigned i = 0; i < 64; ++i) {
        if (timelines[i].manager == g_ecx) { entry = &timelines[i]; break; }
        if (!timelines[i].manager && !entry) entry = &timelines[i];
    }
    /* Spare slots also cover temporary managers. */
    if (!entry) { lifted(); return; }
    entry->manager = g_ecx;
    unsigned whole = ss_fps_whole(&entry->remainder, ticks * step_scale);
    /* Zero-time updates still consume contacts, clear events and finish setup. */
    MEM32(g_esp + 4) = whole;
    lifted();
}

void ss_fps_replay_request(void (*lifted)(void))
{
    /* Record durations can span several ticks; poses retain only 360 ticks. */
    if (MEM32(g_esp + 4) > 360) MEM32(g_esp + 4) = 360;
    lifted();
}

unsigned ss_fps_counter_step(unsigned which)
{
    return half_step ? ss_fps_whole(&counter_phase[which & 1], step_scale) : 1;
}
