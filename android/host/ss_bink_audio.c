/* BioShock native Bink driver adapted to Split/Second Bink 1.9e.
 * Verified 0x18011900: BINKSND size 0x180, PCM fields +20/+24/+28,
 * BestSizeIn16 +2C, OnOff +34, SoundDroppedOut +50, callbacks +158..+17C.
 * Decoder writes a guest staging chunk; Unlock copies into native stereo ring.
 * All movie streams mix with FMOD through ss_audio_native.c's single sink. */
#include "host.h"
#include "ss_audio.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SLOTS        8u
#define SND_TAG      0x4B4E4942u            /* 'BINK' tag and slot in driver-private storage */
#define SND_BEST     0x2Cu
#define SND_DROPPED  0x50u
#define SND_ONOFF    0x34u
#define SND_FREQ     0x20u
#define SND_BITS     0x24u
#define SND_CHANS    0x28u
#define SND_PRIVATE  0x58u
#define SND_BYTES    0x180u

typedef struct {
    int used;
    uint32_t snd, freq, chans, bits;
    uint32_t chunk;                      /* bytes of Bink's PCM per Lock */
    uint32_t stage;                      /* guest staging chunk */
    int16_t *ring;                       /* stereo frames */
    uint32_t ring_frames;
    _Atomic uint64_t in, out;            /* frames written / played */
    _Atomic int gain_l, gain_r;          /* Q15 */
    _Atomic int paused, on, dropped, started;
    int32_t volume, pan;
    uint32_t phase;
    uint64_t frames_in, underruns;
    int peak;
} bink_snd;

static bink_snd slots[SLOTS];
static uint32_t thunk_open;
static bink_snd *slot_of(uint32_t snd)
{
    if (!snd || MEM32(snd + SND_PRIVATE) != SND_TAG) return NULL;
    uint32_t i = MEM32(snd + SND_PRIVATE + 4);
    return i < SLOTS && slots[i].used && slots[i].snd == snd ? &slots[i] : NULL;
}

/* As the DirectSound driver set its buffer: volume up to 0x7FFF is linear
 * (0x7FFF = 0 dB), pan 0..0x10000 becomes (pan - 0x8000) * 10000 / 32768
 * millibels that attenuate the opposite side. */
static void update_gain(bink_snd *s)
{
    float v = (float)(s->volume < 0 ? 0 : s->volume > 0x7FFF ? 0x7FFF : s->volume) / 32767.0f;
    int32_t p = s->pan < 0 ? 0 : s->pan > 0x10000 ? 0x10000 : s->pan;
    float mb = (float)(p - 0x8000) * 10000.0f / 32768.0f;
    float l = mb > 0 ? powf(10.0f, -mb / 2000.0f) : 1.0f, r = mb < 0 ? powf(10.0f, mb / 2000.0f) : 1.0f;
    atomic_store(&s->gain_l, (int)(v * l * 32768.0f));
    atomic_store(&s->gain_r, (int)(v * r * 32768.0f));
}

/* Native callback, shared mixer mutex held. Linear resampling to 48 kHz.
 * Fractional phase is retained across callback boundaries and ring wraps. */
void ss_bink_mix(int32_t *out, uint32_t frames)
{
    for (unsigned k = 0; k < SLOTS; ++k) {
        bink_snd *s = &slots[k];
        if (!s->used || atomic_load(&s->paused) || !atomic_load(&s->on)) continue;
        uint64_t at = atomic_load(&s->out), end = atomic_load(&s->in);
        int gl = atomic_load(&s->gain_l), gr = atomic_load(&s->gain_r);
        for (uint32_t i = 0; i < frames; ++i) {
            uint32_t advance = (s->phase + s->freq) / SS_AUDIO_RATE;
            if (at >= end || (uint64_t)advance > end-at) {
                if (atomic_load(&s->started)) { atomic_store(&s->dropped, 1); ++s->underruns; }
                break;
            }
            const int16_t *a = s->ring + (at % s->ring_frames)*2;
            const int16_t *b = at+1 < end ? s->ring + ((at+1) % s->ring_frames)*2 : a;
            int l = a[0] + (int)((int64_t)(b[0]-a[0])*s->phase / SS_AUDIO_RATE);
            int r = a[1] + (int)((int64_t)(b[1]-a[1])*s->phase / SS_AUDIO_RATE);
            out[2*i] += (l*gl) / 32768; out[2*i+1] += (r*gr) / 32768;
            s->phase = (s->phase+s->freq) % SS_AUDIO_RATE;
            at += advance;
        }
        atomic_store(&s->out, at);
    }
}

static uint32_t ring_free_bytes(bink_snd *s)
{
    uint64_t level = atomic_load(&s->in) - atomic_load(&s->out);
    uint32_t free_frames = level >= s->ring_frames ? 0 : s->ring_frames - (uint32_t)level;
    return free_frames * s->chans * (s->bits / 8u);
}

/* Ready(snd) */
static void snd_ready(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    uint32_t r = 0;
    if (s) {
        if (atomic_load(&s->dropped)) { MEM32(s->snd + SND_DROPPED) = 1; atomic_store(&s->dropped, 0); }
        r = atomic_load(&s->on) && !atomic_load(&s->paused) && ring_free_bytes(s) >= s->chunk;
    }
    g_eax = r;
    g_esp += 8;
    pthread_mutex_unlock(&ss_audio_mutex);
}

/* Lock(snd, U8 **addr, U32 *len) */
static void snd_lock(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    uint32_t addr = ARG(1), len = ARG(2), ok = s && addr && len;
    if (ok) { MEM32(addr) = s->stage; MEM32(len) = s->chunk; }
    g_eax = ok;
    g_esp += 16;
    pthread_mutex_unlock(&ss_audio_mutex);
}

/* Unlock(snd, U32 filled) */
static void snd_unlock(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    uint32_t filled = ARG(1);
    if (s) {
        if (filled > s->chunk) filled = s->chunk;
        uint32_t bytes = s->chans * (s->bits / 8u), frames = bytes ? filled / bytes : 0;
        uint32_t room = ring_free_bytes(s) / (bytes ? bytes : 1);
        if (frames > room) frames = room;
        uint64_t at = atomic_load_explicit(&s->in, memory_order_relaxed);
        const uint8_t *src = (const uint8_t *)GPTR(s->stage);
        for (uint32_t i = 0; i < frames; ++i) {
            int16_t l, r;
            if (s->bits == 16) {
                const int16_t *p = (const int16_t *)src + (size_t)i * s->chans;
                l = p[0]; r = s->chans > 1 ? p[1] : p[0];
            } else {
                const uint8_t *p = src + (size_t)i * s->chans;
                l = (int16_t)((p[0] - 128) * 256); r = s->chans > 1 ? (int16_t)((p[1] - 128) * 256) : l;
            }
            int16_t *f = s->ring + 2u * (uint32_t)((at + i) % s->ring_frames);
            f[0] = l; f[1] = r;
            int a = l < 0 ? -l : l, b = r < 0 ? -r : r;
            if (a > s->peak) s->peak = a;
            if (b > s->peak) s->peak = b;
        }
        atomic_store_explicit(&s->in, at + frames, memory_order_release);
        s->frames_in += frames;
        if (frames) atomic_store(&s->started, 1);
    }
    g_eax = s != NULL;
    g_esp += 12;
    pthread_mutex_unlock(&ss_audio_mutex);
}

static void snd_volume(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    if (s) { s->volume = (int32_t)ARG(1); update_gain(s); }
    g_eax = s != NULL;
    g_esp += 12;
    pthread_mutex_unlock(&ss_audio_mutex);
}

static void snd_pan(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    if (s) { s->pan = (int32_t)ARG(1); update_gain(s); }
    g_eax = s != NULL;
    g_esp += 12;
    pthread_mutex_unlock(&ss_audio_mutex);
}

/* Pause(snd, status): returns whether it is paused now. */
static void snd_pause(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    uint32_t r = 0;
    if (s) { atomic_store(&s->paused, ARG(1) != 0); r = ARG(1) != 0; }
    g_eax = r;
    g_esp += 12;
    pthread_mutex_unlock(&ss_audio_mutex);
}

/* SetOnOff(snd, status): off drops what is queued; returns OnOff. */
static void snd_onoff(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    uint32_t r = 0;
    if (s) {
        int on = ARG(1) != 0;
        if (on != atomic_load(&s->on)) {
            /* Shared mutex excludes callback while discarding queued PCM. */
            atomic_store(&s->on, on);
            atomic_store(&s->out, atomic_load(&s->in));
            atomic_store(&s->started, 0);
            s->phase = 0;
        }
        MEM32(s->snd + SND_ONOFF) = (uint32_t)on;
        r = (uint32_t)on;
    }
    g_eax = r;
    g_esp += 12;
    pthread_mutex_unlock(&ss_audio_mutex);
}

static void snd_close(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    bink_snd *s = slot_of(ARG(0));
    if (s) {
        void_log("[bink-audio] closed: %llu frames queued (%.1f s), peak %d, %llu underruns", (unsigned long long)s->frames_in,
                 s->freq ? (double)s->frames_in / s->freq : 0.0, s->peak, (unsigned long long)s->underruns);
        free(s->ring);
        void_gfree(s->stage);
        MEM32(s->snd + SND_PRIVATE) = 0;
        memset(s, 0, sizeof *s);
    }
    g_eax = 0;
    g_esp += 8;
    pthread_mutex_unlock(&ss_audio_mutex);
}

static void snd_mixbins(void) { g_eax = 0; g_esp += 16; }
static void snd_mixbinvols(void) { g_eax = 0; g_esp += 20; }

/* open(BINKSND *snd, freq, bits, chans, flags, HBINK bink) -> 1 on success */
static void snd_open(void)
{
    pthread_mutex_lock(&ss_audio_mutex);
    uint32_t snd = ARG(0), freq = ARG(1), bits = ARG(2), chans = ARG(3);
    static uint32_t cb[10];
    if (!cb[0]) {
        cb[0] = void_thunk(snd_ready, "bink_snd_ready");
        cb[1] = void_thunk(snd_lock, "bink_snd_lock");
        cb[2] = void_thunk(snd_unlock, "bink_snd_unlock");
        cb[3] = void_thunk(snd_volume, "bink_snd_volume");
        cb[4] = void_thunk(snd_pan, "bink_snd_pan");
        cb[5] = void_thunk(snd_pause, "bink_snd_pause");
        cb[6] = void_thunk(snd_onoff, "bink_snd_onoff");
        cb[7] = void_thunk(snd_close, "bink_snd_close");
        cb[8] = void_thunk(snd_mixbins, "bink_snd_mixbins");
        cb[9] = void_thunk(snd_mixbinvols, "bink_snd_mixbinvols");
    }
    uint32_t result = 0, index = SLOTS;
    for (uint32_t i = 0; i < SLOTS; ++i) if (!slots[i].used) { index = i; break; }
    if (snd && freq >= 4000 && freq <= 192000 && (bits == 8 || bits == 16) && (chans == 1 || chans == 2) && index < SLOTS) {
        bink_snd *s = &slots[index];
        memset(GPTR(snd), 0, SND_BYTES);
        uint32_t per_second = freq * chans * (bits / 8u);
        s->chunk = (per_second * 50u / 1000u + 255u) & ~255u;       /* as the DirectSound driver: 50 ms */
        s->ring_frames = (uint32_t)((uint64_t)freq * 120u / 1000u);  /* 120 ms capacity, shared sink */
        s->ring = (int16_t *)calloc(s->ring_frames, 4u);
        s->stage = void_galloc(s->chunk);
        if (s->ring && s->stage) {
            s->used = 1;
            s->snd = snd; s->freq = freq; s->chans = chans; s->bits = bits;
            s->volume = 0x7FFF; s->pan = 0x8000;
            update_gain(s);
            atomic_store(&s->on, 1);
            for (uint32_t k = 0; k < 10; ++k) MEM32(snd + 0x158u + 4u * k) = cb[k];
            MEM32(snd + SND_BEST) = bits == 8 ? s->chunk * 2u : s->chunk;
            MEM32(snd + SND_ONOFF) = 1;
            MEM32(snd + SND_FREQ) = freq;
            MEM32(snd + SND_BITS) = bits;
            MEM32(snd + SND_CHANS) = chans;
            MEM32(snd + SND_PRIVATE) = SND_TAG;
            MEM32(snd + SND_PRIVATE + 4) = index;
            ss_audio_start();
            result = 1;
        } else {
            free(s->ring);
            if (s->stage) void_gfree(s->stage);
            memset(s, 0, sizeof *s);
        }
    }
    if (!result) void_log("[bink-audio] open refused: %u Hz %u bit %u ch", freq, bits, chans);
    g_eax = result;
    g_esp += 28;
    pthread_mutex_unlock(&ss_audio_mutex);
}

/* BinkOpenDirectSound(param), stdcall: return our sound-driver opener. */
void ss_bink_open_sound(void)
{
    if (!thunk_open) thunk_open = void_thunk(snd_open, "ss_bink_snd_open");
    g_eax = thunk_open; g_esp += 8;
}
