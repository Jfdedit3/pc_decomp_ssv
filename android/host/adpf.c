/* copied from crashday/android/host/adpf.c 2026-12-05, adapted for split_second_pc */
/* ADPF work-duration hints for the thread that calls the guest's Direct3D 9 Present (the game thread).
 *
 * After UT3 (ut3/android/host/adpf.c): one APerformanceHint session per presenting thread, target = the
 * frame limit of the launcher/game (default 60 FPS = 16666666 ns). The work interval of a frame starts when
 * the previous Present returned to the game (after the host limiter d3d_gl_frame_pace, its no-wait paths
 * included, and the guest-machine hand-off) and ends at the next incoming Present, BEFORE the native present
 * (d3d_gl_present: render-thread hand-off, eglSwapBuffers or cdr_vk_present) and the limiter. Both renderers
 * (OpenGL ES and Vulkan on the system driver, Turnip or PanVK) share these two call sites (d3d9_device.c
 * dev_Present, d3d9_resource.c sc_Present), so the interval is the same for all of them. It is CPU producer
 * work only: no GPU time, no wait for the render thread or the display.
 *
 * The launcher's option "adpf" (PORT_OPTION_ADPF) is off by default (the owner's decision of 25 November
 * 2026): unset, "0" or anything but "1"/"true" opens no session and looks up no API, one log line.
 * No guest state, CPU affinity or pacing is changed. tools/test_adpf.py runs this file on the PC. */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <errno.h>
#include <time.h>
#include <string.h>
#ifndef CRASHDAY_ADPF_TEST
#include <stdatomic.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdio.h>
#endif /* else the PC harness supplies C11 atomics, dlopen/dlsym, pthread_once/key/setspecific, syscall, clock_gettime */

extern void void_log(const char *, ...);
typedef struct APerformanceHintManager APerformanceHintManager;
typedef struct APerformanceHintSession APerformanceHintSession;
/* Exact API 33 C signatures from the NDK 27 performance_hint.h; looked up at run time, so the APK keeps
 * minSdk 26 and an older system only logs "unavailable". */
static struct {
    APerformanceHintManager *(*manager)(void);
    int64_t (*rate)(APerformanceHintManager *); /* getPreferredUpdateRateNanos; optional */
    APerformanceHintSession *(*create)(APerformanceHintManager *, const int32_t *, size_t, int64_t);
    int (*update)(APerformanceHintSession *, int64_t); /* updateTargetWorkDuration; optional */
    int (*report)(APerformanceHintSession *, int64_t);
    void (*close)(APerformanceHintSession *);
    APerformanceHintManager *instance;
    int ready;
} adpf_api;
static pthread_once_t adpf_once = PTHREAD_ONCE_INIT;
static pthread_key_t adpf_key;
/* Low bit blocks work; upper bits cancel intervals across every lifecycle event.
 * Starts blocked until Android publishes the first ready lifecycle snapshot (nativeSurface). */
static _Atomic uint64_t adpf_epoch = 1;
static _Atomic int64_t adpf_target_ns = INT64_C(16666666);
/* P5q: absent SS_ADPF_WIDE keeps the pre-P5q path (launcher option, one tid, full frame target).
 * "1" opens one session for every noted guest tid plus d3d9-render and ss-fmod-native, target
 * 70% of the frame period, prefer-power-efficiency off, and API 36 workload hints when present.
 * "0" forces that path off even if SS_ADPF_WIDE_DEFAULT is later flipped. */
#ifndef SS_ADPF_WIDE_DEFAULT
#define SS_ADPF_WIDE_DEFAULT 0
#endif
static int adpf_wide;
static int (*adpf_set_threads)(APerformanceHintSession *, const int32_t *, size_t);
static int (*adpf_prefer_efficiency)(APerformanceHintSession *, int);
static int (*adpf_workload_increase)(APerformanceHintSession *, int, int, const char *);
static int (*adpf_workload_spike)(APerformanceHintSession *, int, int, const char *);
#define ADPF_TID_CAP 48
static int32_t adpf_noted[ADPF_TID_CAP];
static int adpf_noted_count, adpf_noted_gen, adpf_applied_gen, adpf_set_threads_logged;
static pthread_mutex_t adpf_tid_mu = PTHREAD_MUTEX_INITIALIZER;
static int64_t adpf_last_increase, adpf_last_spike;

/* The frame limit in FPS (android_main.c nativeConfigure, before the game thread starts and whenever the
 * limit changes); the owner thread applies a change to its open session at its next frame. */
void crashday_adpf_set_target(float fps)
{
    if (fps >= 1.0f && fps <= 1000.0f)
        atomic_store_explicit(&adpf_target_ns, (int64_t)(1e9 / (double)fps), memory_order_relaxed);
}

typedef struct {
    APerformanceHintSession *session;
    int32_t tid;
    int failed, armed;
    uint64_t epoch;
    int64_t start, target;
} adpf_thread;
static _Thread_local adpf_thread adpf_tls;

/* Thread-exit fallback: the key holds the session itself, not a pointer into (possibly emulated) TLS. */
static void adpf_destroy(void *session)
{
    if (session) adpf_api.close((APerformanceHintSession *)session);
}

static int adpf_wide_requested(void)
{
    const char *flag = getenv("SS_ADPF_WIDE");
    if (flag && *flag) return strcmp(flag, "0") && strcmp(flag, "false");
    return SS_ADPF_WIDE_DEFAULT;
}

/* Guest, render and FMOD producer threads register before the first reported frame. */
void crashday_adpf_note_tid(int32_t tid)
{
    if (tid <= 0) return;
    pthread_mutex_lock(&adpf_tid_mu);
    for (int i = 0; i < adpf_noted_count; ++i) if (adpf_noted[i] == tid) { pthread_mutex_unlock(&adpf_tid_mu); return; }
    if (adpf_noted_count < ADPF_TID_CAP) { adpf_noted[adpf_noted_count++] = tid; ++adpf_noted_gen; }
    pthread_mutex_unlock(&adpf_tid_mu);
}

static int adpf_tid_alive(int32_t tid)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/self/task/%d", tid);
    return access(path, F_OK) == 0;
}

static int adpf_copy_tids(int32_t *out, int cap, int *gen)
{
    pthread_mutex_lock(&adpf_tid_mu);
    int n = 0;
    for (int i = 0; i < adpf_noted_count && n < cap; ++i) {
        if (adpf_tid_alive(adpf_noted[i])) out[n++] = adpf_noted[i];
    }
    if (gen) *gen = adpf_noted_gen;
    pthread_mutex_unlock(&adpf_tid_mu);
    return n;
}

static void adpf_load(void)
{
    /* Read once per process before any API lookup. */
    const char *option = getenv("PORT_OPTION_ADPF");
    int opted = option && (!strcmp(option, "1") || !strcmp(option, "true"));
    adpf_wide = adpf_wide_requested();
    if (!opted && !adpf_wide) {
        void_log("[adpf] off (launcher option %s, wide %d)", option ? option : "unset", adpf_wide);
        return;
    }
    /* Keep the system DSO loaded while TLS destructors may still use its API. */
    void *library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!library) { void_log("[adpf] unavailable: libandroid.so"); return; }
    *(void **)&adpf_api.manager = dlsym(library, "APerformanceHint_getManager");
    *(void **)&adpf_api.rate = dlsym(library, "APerformanceHint_getPreferredUpdateRateNanos");
    *(void **)&adpf_api.create = dlsym(library, "APerformanceHint_createSession");
    *(void **)&adpf_api.update = dlsym(library, "APerformanceHint_updateTargetWorkDuration");
    *(void **)&adpf_api.report = dlsym(library, "APerformanceHint_reportActualWorkDuration");
    *(void **)&adpf_api.close = dlsym(library, "APerformanceHint_closeSession");
    *(void **)&adpf_set_threads = dlsym(library, "APerformanceHint_setThreads");
    *(void **)&adpf_prefer_efficiency = dlsym(library, "APerformanceHint_setPreferPowerEfficiency");
    *(void **)&adpf_workload_increase = dlsym(library, "APerformanceHint_notifyWorkloadIncrease");
    *(void **)&adpf_workload_spike = dlsym(library, "APerformanceHint_notifyWorkloadSpike");
    if (!adpf_api.manager || !adpf_api.create || !adpf_api.report || !adpf_api.close) {
        void_log("[adpf] unavailable: native API33 entrypoints"); return;
    }
    adpf_api.instance = adpf_api.manager();
    if (!adpf_api.instance) { void_log("[adpf] unavailable: manager"); return; }
    /* A power HAL without hint sessions reports a negative preferred rate (dumpsys performance_hint:
     * "HAL Support: false", e.g. realme RMX3371 on Android 15): no session can open, so none is requested. */
    int64_t rate = adpf_api.rate ? adpf_api.rate(adpf_api.instance) : 0;
    if (rate < 0) { void_log("[adpf] unavailable: no hint sessions (preferred rate %lld)", (long long)rate); return; }
    int error = pthread_key_create(&adpf_key, adpf_destroy);
    if (error) { void_log("[adpf] TLS key failed %d", error); return; }
    adpf_api.ready = 1;
}

static int64_t adpf_now(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) || time.tv_sec < 0 || time.tv_nsec < 0 ||
        time.tv_nsec >= 1000000000 || time.tv_sec > (INT64_MAX - time.tv_nsec) / INT64_C(1000000000)) return 0;
    return (int64_t)time.tv_sec * INT64_C(1000000000) + time.tv_nsec;
}

/* Android UI thread (nativeSurface, nativePause): a pure atomic cancellation, never an API close/report.
 * `blocked` is the combined (paused || no Surface) snapshot. */
void crashday_adpf_cancel(int blocked)
{
    uint64_t before = atomic_load_explicit(&adpf_epoch, memory_order_acquire), after;
    do {
        after = ((before & ~UINT64_C(1)) + 2u) | (blocked ? 1u : 0u);
    } while (!atomic_compare_exchange_weak_explicit(&adpf_epoch, &before, after,
                                                   memory_order_acq_rel, memory_order_acquire));
}

/* Start of the frame's CPU work: the guest Present is about to return to the game, after the limiter
 * (its no-wait paths included) and the machine hand-off. */
void crashday_adpf_work_begin(void)
{
    int saved_errno = errno;
    adpf_thread *thread = &adpf_tls;
    thread->armed = 0;
    uint64_t epoch = atomic_load_explicit(&adpf_epoch, memory_order_acquire);
    if ((epoch & 1u) || thread->failed) goto done;
    pthread_once(&adpf_once, adpf_load);
    if (!adpf_api.ready) goto done;
    int64_t frame = atomic_load_explicit(&adpf_target_ns, memory_order_relaxed);
    /* 0.70 x the frame period: schedutil's fixed point otherwise sizes the prime core for the average frame. */
    /* userdata adpf-target (SS_ADPF_TARGET_PCT, 20..100, gen 33): wide-mode percent of the frame period. */
    static int target_pct = -1;
    if (target_pct < 0) {
        const char *pct = getenv("SS_ADPF_TARGET_PCT");
        int v = pct ? atoi(pct) : 0;
        target_pct = v >= 20 && v <= 100 ? v : 70;
        if (adpf_wide) void_log("[adpf] wide target %d%% of the frame", target_pct);
    }
    int64_t target = adpf_wide ? frame * target_pct / 100 : frame;
    if (target < 1000000) target = 1000000;
    if (!thread->session) {
        thread->tid = (int32_t)syscall(SYS_gettid);
        if (thread->tid <= 0) { thread->failed = 1; goto done; }
        crashday_adpf_note_tid(thread->tid);
        int32_t tids[ADPF_TID_CAP];
        int n = adpf_wide ? adpf_copy_tids(tids, ADPF_TID_CAP, &adpf_applied_gen) : 0;
        if (n < 1) { tids[0] = thread->tid; n = 1; }
        thread->session = adpf_api.create(adpf_api.instance, tids, (size_t)n, target);
        if (!thread->session) {
            thread->failed = 1;
            void_log("[adpf] session unavailable for tid %d", thread->tid);
            goto done;
        }
        int error = pthread_setspecific(adpf_key, thread->session);
        if (error) {
            adpf_api.close(thread->session); thread->session = NULL; thread->failed = 1;
            void_log("[adpf] TLS registration failed %d", error); goto done;
        }
        thread->target = target;
        if (adpf_wide && adpf_prefer_efficiency) {
            int pe = adpf_prefer_efficiency(thread->session, 0);
            void_log("[adpf] setPreferPowerEfficiency(false) status %d", pe);
        }
        void_log("[adpf] session tid %d target %lld ns wide %d increase %d spike %d",
            thread->tid, (long long)target, adpf_wide,
            adpf_workload_increase != NULL, adpf_workload_spike != NULL);
        /* The one-time lookup/session setup is not a steady workload sample. */
        goto done;
    }
    if (target != thread->target) {
        /* A new frame limit (display rate or the game's refresh choice): owner-only API call. */
        thread->target = target;
        int error = adpf_api.update ? adpf_api.update(thread->session, target) : -1;
        if (error) void_log("[adpf] target %lld ns not applied tid %d status %d", (long long)target, thread->tid, error);
        else void_log("[adpf] target %lld ns tid %d", (long long)target, thread->tid);
    }
    if (adpf_wide && adpf_set_threads) {
        int32_t tids[ADPF_TID_CAP];
        int gen = 0;
        int n = adpf_copy_tids(tids, ADPF_TID_CAP, &gen);
        if (n > 0 && gen != adpf_applied_gen) {
            int error = adpf_set_threads(thread->session, tids, (size_t)n);
            if (error && !adpf_set_threads_logged) {
                adpf_set_threads_logged = 1;
                void_log("[adpf] setThreads %d status %d", n, error);
            } else if (!error) {
                adpf_applied_gen = gen;
                void_log("[adpf] setThreads %d", n);
            }
        }
    }
    thread->start = adpf_now();
    if (thread->start > 0 && atomic_load_explicit(&adpf_epoch, memory_order_acquire) == epoch) {
        thread->epoch = epoch; thread->armed = 1;
    }
done:
    errno = saved_errno;
}

/* End of the frame's CPU work: the incoming guest Present, BEFORE the native present and the limiter.
 * One sample per frame: a second end without a begin reports nothing. */
void crashday_adpf_work_end(void)
{
    int saved_errno = errno;
    adpf_thread *thread = &adpf_tls;
    if (!thread->armed) goto done;
    thread->armed = 0;
    int64_t end = adpf_now();
    uint64_t epoch = atomic_load_explicit(&adpf_epoch, memory_order_acquire);
    if (epoch != thread->epoch || (epoch & 1u) || end <= thread->start) goto done;
    int64_t actual = end - thread->start;
    int error = adpf_api.report(thread->session, actual);
    if (!error && adpf_wide) {
        /* Hints are rate-limited by the framework; do not send them every long frame. */
        if (actual > INT64_C(80000000) && adpf_workload_spike && end - adpf_last_spike > INT64_C(1000000000)) {
            adpf_last_spike = end;
            (void)adpf_workload_spike(thread->session, 1, 0, "loading");
        } else if (actual > INT64_C(34000000) && adpf_workload_increase && end - adpf_last_increase > INT64_C(500000000)) {
            adpf_last_increase = end;
            (void)adpf_workload_increase(thread->session, 1, 0, "long-frame");
        }
    }
    if (error) {
        /* Owner-only close; UI cancellation never races this API operation.
         * Disable after communication/argument failure rather than churn per frame. */
        pthread_setspecific(adpf_key, NULL);
        adpf_api.close(thread->session); thread->session = NULL; thread->failed = 1;
        void_log("[adpf] report failed tid %d status %d", thread->tid, error);
    }
done:
    errno = saved_errno;
}

/* Normal shutdown (android_main.c run_game, main.c void_process_exit): closes the calling thread's own
 * session only, so a call from another thread leaves the owner's session alone; pthread TLS destruction is
 * the fallback for a thread that ends without it. */
void crashday_adpf_thread_close(void)
{
    int saved_errno = errno;
    adpf_thread *thread = &adpf_tls;
    if (thread->session) {
        pthread_setspecific(adpf_key, NULL);
        adpf_api.close(thread->session);
        void_log("[adpf] session closed tid %d", thread->tid);
    }
    memset(thread, 0, sizeof *thread);
    errno = saved_errno;
}
