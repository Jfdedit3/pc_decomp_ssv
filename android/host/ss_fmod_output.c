/* Adapted from BioShock's output-description seam. Offsets are FMOD 4.28.9,
 * not BioShock's older 0x90-byte description. Original DSP/mixer stays lifted. */
#include "host.h"
#include "ss_audio.h"
#include <string.h>
#include <stdatomic.h>
#include <unistd.h>
#include <sys/sysinfo.h>
#include <stdio.h>

#define FIFO 32768u
static _Atomic uint32_t lead_frames = 9600u;
_Static_assert(FIFO > 28800u + 2048u, "ring must hold lead plus one expanded producer block");
static int16_t pcm[FIFO * 2];
static _Atomic uint64_t written, played;
static uint32_t recovery_frames;
static uint32_t state, channels, scratch;
static _Atomic int running, ready;
static _Atomic int producing;
static uint64_t errors;
static uint32_t producer_block = SS_AUDIO_BLOCK;
static _Atomic uint64_t short_frames, short_callbacks;
static uint64_t produced_blocks;

/* Immutable after first use; the launcher imports the files-dir override. */
static pthread_once_t profile_once = PTHREAD_ONCE_INIT;
static uint32_t mixer_rate;
static int light_low_ram;
static uint32_t max_software_channels;
static void audio_profile_init(void)
{
    long max_khz = 0;
    for (unsigned cpu = 0; cpu < 256; ++cpu) {
        char path[128]; long khz = 0;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%u/cpufreq/cpuinfo_max_freq", cpu);
        FILE *f = fopen(path, "r");
        if (f) { if (fscanf(f, "%ld", &khz) == 1 && khz > max_khz) max_khz = khz; fclose(f); }
    }
    struct sysinfo info;
    uint64_t ram = sysinfo(&info) == 0 ? (uint64_t)info.totalram * info.mem_unit : 0;
    const char *profile = getenv("SS_AUDIO_PROFILE");
    int automatic = !profile || !strcmp(profile, "auto");
    int light = automatic ? ((max_khz && max_khz < 2600000) || (ram && ram < 4ull*1024*1024*1024)) : !strcmp(profile, "light");
    if (!automatic && strcmp(profile, "light") && strcmp(profile, "full")) {
        light = 1; /* Invalid override: prefer audio headroom. */
    }
    const char *cap = getenv("SS_FMOD_MAX_CHANNELS");
    char *end = NULL;
    unsigned long n = cap ? strtoul(cap, &end, 10) : 0;
    if (cap && *cap >= '0' && *cap <= '9' && end && !*end && n >= 8 && n <= 64)
        max_software_channels = (uint32_t)n;
    const char *no_reverb = getenv("SS_FMOD_NO_REVERB");
    void_log("[fmodcpu] profile=%s reverb=%s max_channels=%u",
        light ? "light" : "full", no_reverb && !strcmp(no_reverb, "1") ? "off" : "on",
        (light && ram && ram < 4ull*1024*1024*1024 && (!max_software_channels || max_software_channels > 16u)) ? 16u : max_software_channels);
    light_low_ram = light && ram && ram < 4ull*1024*1024*1024;
    mixer_rate = light ? 24000u : SS_AUDIO_RATE;
    /* Low-end guest/file-I/O bursts exceed 200 ms: keep 600 ms of native PCM. */
    lead_frames = light ? 28800u : 9600u;
    void_log("[audio] profile=%s reason=%s max_khz=%ld ram_mb=%llu mixer_rate=%u lead_frames=%u",
        light ? "light" : "full", automatic ? "cpu-frequency-or-ram" : "override",
        max_khz, (unsigned long long)(ram / (1024*1024)), mixer_rate, lead_frames);
}
uint32_t ss_audio_mixer_rate(void)
{
    pthread_once(&profile_once, audio_profile_init);
    return mixer_rate;
}

/* FMOD virtualizes quieter voices beyond this software-mixing budget. */
uint32_t ss_audio_software_channels(uint32_t requested)
{
    ss_audio_mixer_rate();
    uint32_t effective = light_low_ram && requested > 16u ? 16u : requested;
    return max_software_channels && effective > max_software_channels ? max_software_channels : effective;
}

/* Called only by the native control/producer thread, with the guest machine.
 * FMOD's state+4 readfrommixer callback is installed by SystemI before init. */
/* Advisory only: lifecycle can change before the worker gets the machine.
 * Do not read guest pointers here. The authoritative checks remain below. */
int ss_fmod_needs_produce(void)
{
    if (!atomic_load_explicit(&running, memory_order_acquire) ||
        !atomic_load_explicit(&ready, memory_order_acquire)) return 0;
    uint64_t publish = atomic_load_explicit(&written, memory_order_acquire);
    uint64_t consumed = atomic_load_explicit(&played, memory_order_acquire);
    /* A concurrent consume/reset can make this snapshot inconsistent; unsigned
     * underflow just defers the advisory retry to the next 2 ms poll. */
    return publish - consumed < atomic_load_explicit(&lead_frames, memory_order_relaxed);
}

int ss_fmod_produce(void)
{
    if (!running || !state || !scratch) return 0;
    /* SPSC indices: release/acquire publication protects the PCM slots.
     * The producer never needs the real-time callback's mutex. */
    uint64_t publish = atomic_load_explicit(&written, memory_order_relaxed);
    uint64_t level = publish - atomic_load_explicit(&played, memory_order_acquire);
    uint64_t shorts = atomic_load_explicit(&short_frames, memory_order_relaxed);
    uint64_t underflows = atomic_load_explicit(&short_callbacks, memory_order_relaxed);
    static int profile = -1;
    static uint64_t report_at, report_blocks, report_shorts, report_underflows;
    if (profile < 0) { const char *s = getenv("SS_FRAME_LOG"); profile = s && !strcmp(s, "1"); }
    if (profile) {
        uint64_t now = void_monotonic_ns();
        if (!report_at) { report_at = now; report_blocks = produced_blocks; report_shorts = shorts; report_underflows = underflows; }
        if (now - report_at >= 1000000000ull) {
            void_log("[ss-audio] producer block=%u mixes=%.1f/s queued=%llu short_frames=%llu underflow_callbacks=%llu",
                producer_block, (produced_blocks-report_blocks)*1e9/(now-report_at),
                (unsigned long long)level, (unsigned long long)(shorts-report_shorts),
                (unsigned long long)(underflows-report_underflows));
            report_at=now; report_blocks=produced_blocks; report_shorts=shorts; report_underflows=underflows;
        }
    }
    if (level >= lead_frames) return 0;
    ++produced_blocks;
    atomic_store(&producing, 1);
    uint32_t args[3] = {state, scratch, producer_block};
    uint32_t reader = MEM32(state + 4);
    if (!reader || void_call_guest(reader, 3, args, 1)) {
        memset(GPTR(scratch), 0, producer_block * channels * 2);
        if (++errors <= 4) void_log("[ss-audio] FMOD readfrommixer failed");
    }
    const int16_t *src = GPTR(scratch);
    /* Single producer: fill only unpublished slots, then publish with release ordering. 
     * lead_frames + maximum expanded block < FIFO; readable PCM cannot overlap.
     * Stop/close wait for producing before resetting indices or freeing scratch. */
    unsigned repeat = SS_AUDIO_RATE / mixer_rate;
    for (unsigned i = 0; i < producer_block; ++i) {
        float l = src[i * channels], r = channels > 1 ? src[i * channels + 1] : l;
        if (channels > 2) { l += .7071f * src[i * channels + 2]; r += .7071f * src[i * channels + 2]; }
        for (unsigned c = 4; c + 1 < channels; c += 2) {
            l += .7071f * src[i * channels + c]; r += .7071f * src[i * channels + c + 1];
        }
        int16_t left = l > 32767 ? 32767 : l < -32768 ? -32768 : (int16_t)l;
        int16_t right = r > 32767 ? 32767 : r < -32768 ? -32768 : (int16_t)r;
        /* Causal linear 2x interpolation. History survives block boundaries. */
        unsigned at = (unsigned)(publish % FIFO) * 2;
        if (repeat == 2) {
            unsigned prev = (unsigned)((publish + FIFO - 1) % FIFO) * 2;
            pcm[at] = publish ? ((int32_t)pcm[prev] + left) / 2 : left;
            pcm[at+1] = publish ? ((int32_t)pcm[prev+1] + right) / 2 : right;
            ++publish;
            at = (unsigned)(publish % FIFO) * 2;
        }
        pcm[at] = left; pcm[at+1] = right;
        ++publish;
    }
    atomic_store_explicit(&written, publish, memory_order_release);
    atomic_store(&producing, 0);
    return 1;
}

/* Native callback, ss_audio_mutex held. No guest calls. */
void ss_fmod_mix(int32_t *out, uint32_t frames)
{
    uint64_t read = atomic_load_explicit(&played, memory_order_relaxed);
    uint64_t level = atomic_load_explicit(&written, memory_order_acquire) - read;
    uint32_t n = level < frames ? (uint32_t)level : frames;
    atomic_fetch_add_explicit(&short_frames, frames - n, memory_order_relaxed);
    if (n < frames) atomic_fetch_add_explicit(&short_callbacks, 1, memory_order_relaxed);
    for (uint32_t i = 0; i < n; ++i) {
        unsigned at = (unsigned)((read + i) % FIFO) * 2;
        /* Fade the final 5 ms already queued before exhaustion, and the first
         * 5 ms after recovery. Empty frames remain empty and counted above. */
        uint32_t gain = level-i-1 < 240u ? (uint32_t)(level-i-1) : 240u;
        if (recovery_frames) {
            uint32_t rise = 240u - recovery_frames--;
            if (rise < gain) gain = rise;
        }
        out[2*i] += (int32_t)pcm[at] * (int32_t)gain / 240;
        out[2*i+1] += (int32_t)pcm[at+1] * (int32_t)gain / 240;
    }
    if (level <= frames) recovery_frames = 240u;
    atomic_store_explicit(&played, read + n, memory_order_release);
}

static void drivers(void) { if (ARG(1)) MEM32(ARG(1)) = 1; g_eax = ARG(1) ? 0 : 37; g_esp += 12; }
static void driver_info(void)
{
    uint32_t dst = ARG(2), n = ARG(3), guid = ARG(4);
    const char *name = "Android AAudio";
    if (dst && n) { size_t len = strlen(name); if (len >= n) len = n - 1; memcpy(GPTR(dst), name, len); MEM8(dst+len) = 0; }
    if (guid) memset(GPTR(guid), 0, 16);
    g_eax = ARG(1) ? 37 : 0; g_esp += 24;
}
/* getdrivercaps_ex(state,id,caps,min,max,mode,speakers,hw2d,hw3d). */
static void caps(void)
{
    static const uint32_t values[7] = {0x12, 4000, 192000, 2, 2, 0, 0};
    for (unsigned i = 0; i < 7; ++i) if (ARG(i+2)) MEM32(ARG(i+2)) = values[i];
    g_eax = ARG(1) ? 37 : 0; g_esp += 40;
}
/* init_ex(state,driver,flags,rate*,channels,format*,speakermode*,
 *         dsplen,dspnum,hw2d,hw3d,extra): observed call at 0x1002849C. */
static void init(void)
{
    uint32_t s = ARG(0), rate = ARG(3), count = ARG(4), format = ARG(5);
    if (state || !s || !rate || !format || !count || count > 8) { g_eax = 62; g_esp += 52; return; }
    const char *block = getenv("SS_FMOD_BLOCK");
    producer_block = block && !strcmp(block, "480") ? SS_AUDIO_BLOCK : 1024;
    ss_audio_mixer_rate();
    if (!scratch) scratch = void_galloc(producer_block * 8 * 2);
    if (!scratch) { g_eax = 44; g_esp += 52; return; }
    state = s; channels = count; errors = 0;
    MEM32(rate) = mixer_rate; MEM32(format) = 2;
    pthread_mutex_lock(&ss_audio_mutex); written = played = 0; recovery_frames = 0; pthread_mutex_unlock(&ss_audio_mutex);
    atomic_store_explicit(&ready, 1, memory_order_release);
    ss_audio_start();
    void_log("[ss-audio] FMOD native output: %u Hz PCM16, %u channels, DSP %u x %u", mixer_rate, count, ARG(7), ARG(8));
    g_eax = 0; g_esp += 52;
}
static void start(void) { running = 1; g_eax = 0; g_esp += 8; }
static void stop_producer(void)
{
    running = 0;
    /* A guest DSP/file read may have released the machine. Let it finish
     * before close frees scratch or FMOD destroys its Output object. */
    if (atomic_load(&producing)) {
        void_blocking_begin();
        while (atomic_load(&producing)) usleep(1000);
        void_blocking_end();
    }
}
static void stop(void) { stop_producer(); g_eax = 0; g_esp += 8; }
static void close_output(void)
{
    stop_producer();
    atomic_store_explicit(&ready, 0, memory_order_release);
    state = 0;
    pthread_mutex_lock(&ss_audio_mutex); written = played = 0; recovery_frames = 0; pthread_mutex_unlock(&ss_audio_mutex);
    if (scratch) { void_gfree(scratch); scratch = 0; }
    g_eax = 0; g_esp += 8;
}
static void update(void) { g_eax = 0; g_esp += 8; }
static void handle(void) { if (ARG(1)) MEM32(ARG(1)) = 0; g_eax = 0; g_esp += 12; }

void ss_fmod_description(void)
{
    static uint32_t desc;
    if (!desc) {
        desc = void_galloc(0xA4);
        if (!desc) void_fatal("FMOD native output description allocation failed");
        memset(GPTR(desc), 0, 0xA4);
        MEM32(desc) = void_gstrdup("FMOD SplitSecond AAudio Output");
        MEM32(desc+4) = 0x10100;
        MEM32(desc+8) = 0; /* nonpolled: native producer calls readfrommixer */
        MEM32(desc+0x0C) = void_thunk(drivers, "ss_fmod_drivers");
        MEM32(desc+0x54) = void_thunk(driver_info, "ss_fmod_driver_info");
        MEM32(desc+0x5C) = void_thunk(caps, "ss_fmod_caps_ex");
        MEM32(desc+0x60) = void_thunk(init, "ss_fmod_init_ex");
        MEM32(desc+0x64) = void_thunk(start, "ss_fmod_start");
        MEM32(desc+0x68) = void_thunk(stop, "ss_fmod_stop");
        MEM32(desc+0x1C) = void_thunk(close_output, "ss_fmod_close");
        MEM32(desc+0x20) = void_thunk(update, "ss_fmod_update");
        MEM32(desc+0x24) = void_thunk(handle, "ss_fmod_handle");
        MEM32(desc+0x40) = 6; /* replace built-in DSOUND selection, no DS object */
        MEM32(desc+0x44) = 0; /* plain FMOD Output, no hardware sample callbacks */
    }
    g_eax = desc; g_esp += 4; /* cdecl factory */
}
