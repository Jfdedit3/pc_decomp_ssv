/* Ported from back-on-air (https://github.com/xenophobentx/back-on-air),
 * commit 02f2ede5ff9f, src/picture.cpp and src/mblur.cpp. Copyright (c) 2026 xenophobentx.
 * MIT License, see THIRD_PARTY_NOTICES.md. Changes: retail guest wrappers and GLES settings. */
#include "host.h"
#include "ss_boa.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <math.h>
extern float port_fps_frame_scale(void);

static atomic_int options[BOA_COUNT];
static pthread_once_t once = PTHREAD_ONCE_INIT;
static const char *const names[BOA_COUNT] = { "MOTION_BLUR", "VIGNETTE", "SCREEN_GRADIENT", "LENS_FLARE", "EXPLOSION_SHAKE", "DEBAND", "ANISOTROPY", "AA", "SHARPEN", "SHADOW_SOFTNESS", "SHADOW_DISTANCE", "OPPONENT_CARS" };
static const int defaults[BOA_COUNT] = { 0, 1, 1, 1, 1, 1, 0, 0, 0, 100, 100, 0 };
static const int limits[BOA_COUNT] = { 2, 1, 1, 1, 1, 1, 16, 1, 100, 150, 200, 1 };
static int valid(unsigned i, int v)
{
    if (i >= BOA_COUNT || v < 0 || v > limits[i]) return 0;
    if (i == BOA_ANISO) return v == 0 || v == 1 || v == 2 || v == 4 || v == 8 || v == 16;
    if (i == BOA_SHARPEN) return v % 25 == 0;
    if (i == BOA_SOFTNESS) return v >= 75 && v % 25 == 0;
    if (i == BOA_SHADOW_DISTANCE) return v == 100 || v == 150 || v == 200;
    return 1;
}
static void init(void)
{
    for (unsigned i = 0; i < BOA_COUNT; ++i) {
        char key[64]; snprintf(key, sizeof key, "SS_BOA_%s", names[i]);
        const char *s = getenv(key);
        int v = s ? atoi(s) : defaults[i];
        if (!valid(i, v)) v = defaults[i];
        atomic_store(&options[i], v);
        void_log("[boa] %s %d", names[i], v);
    }
}
int ss_boa_get(unsigned i) { pthread_once(&once, init); return i < BOA_COUNT ? atomic_load(&options[i]) : 0; }
void ss_boa_set(unsigned i, int v)
{
    pthread_once(&once, init);
    if (valid(i, v)) { atomic_store(&options[i], v); void_log("[boa] %s %d live", names[i], v); }
}
/* Observe level reloads without treating our own last write as the title's value. */
static void hold_byte(unsigned i, uint32_t va, int active, uint8_t want)
{
    static uint8_t title[3], last[3], have[3];
    uint8_t now = MEM8(va);
    if (!have[i] || now != last[i]) { title[i] = now; have[i] = 1; }
    uint8_t next = active ? want : title[i];
    if (now != next) { MEM8(va) = next; void_log("[boa] values re-applied %08X %u", va, next); }
    last[i] = next;
}
static void hold_rivals(void)
{
    static uint32_t title[2], last[2];
    static int have;
    int active = ss_boa_get(BOA_RIVALS);
    if (!active && !have) return;
    const uint32_t va[] = { 0xD2D4C0u, 0xD2D4D0u }, want[] = { 31u, 0x43480000u }; /* 200 m */
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t now = MEM32(va[i]);
        if (!have || now != last[i]) title[i] = now;
        uint32_t next = active ? want[i] : title[i];
        if (now != next) { MEM32(va[i]) = next; void_log("[boa] values re-applied rival detail %08X", va[i]); }
        last[i] = next;
    }
    have = 1;
}
void ss_boa_present(void)
{
    hold_rivals();
    hold_byte(0, 0xD0C724u, !ss_boa_get(BOA_FLARE), 0);
    hold_byte(1, 0xD2D548u, !ss_boa_get(BOA_FLARE), 0);
    hold_byte(2, 0xD7E6D4u, !ss_boa_get(BOA_SHAKE), 1);
}
void ss_boa_motion_blur(void (*lifted)(void))
{
    if (!MEM8(MEM32(g_ecx + 4) + 8)) { lifted(); return; }
    uint32_t p = MEM32(g_ecx + 0x14);
    if (!p) { lifted(); return; }
    p += 0x14;
    float saved = MEMF(p), factor = 1.0f;
    static float last_factor = 1.0f;
    int mode = ss_boa_get(BOA_BLUR);
    if (!mode) {
        float scale = port_fps_frame_scale();
        if (scale > 0) last_factor = fminf(4.0f, fmaxf(1.0f, 1.0f / scale));
        factor = last_factor;
    }
    MEMF(p) = mode == 2 ? 0.0f : saved * factor;
    lifted();
    MEMF(p) = saved;
}
void ss_boa_grade(void (*lifted)(void))
{
    if (!MEM8(MEM32(g_ecx + 4) + 8)) { lifted(); return; }
    uint32_t p = MEM32(g_ecx + 0x14);
    if (!p) { lifted(); return; }
    float a = MEMF(p + 0x48), b = MEMF(p + 0x4C), c = MEMF(p + 0x2C);
    if (!ss_boa_get(BOA_VIGNETTE)) MEMF(p + 0x48) = MEMF(p + 0x4C) = 0;
    if (!ss_boa_get(BOA_GRADIENT)) MEMF(p + 0x2C) = 0;
    lifted();
    MEMF(p + 0x48) = a; MEMF(p + 0x4C) = b; MEMF(p + 0x2C) = c;
}

/* Method from back-on-air src/quality.cpp, FirstSplitWeight and Csm*Hook.
 * Setup records have a 0x10-byte prefix; compare records do not (verified in retail lifted code). */
static void shadow_record(void (*lifted)(void), int setup)
{
    float distance = ss_boa_get(BOA_SHADOW_DISTANCE) / 100.0f;
    float softness = ss_boa_get(BOA_SOFTNESS) / 100.0f;
    if (distance == 1.0f && softness == 1.0f) { lifted(); return; }
    static _Thread_local uint32_t copy;
    if (!copy) copy = void_heap_alloc(0, 0x40, 1);
    if (!copy) { lifted(); return; }
    uint32_t sp = g_esp, original = MEM32(sp + 4), prefix = setup ? 0x10u : 0;
    memcpy(GPTR(copy), GPTR(original), setup ? 0x40u : 0x30u);
    MEMF(copy + prefix + 4) *= distance;
    MEMF(copy + prefix + 8) *= distance;
    MEMF(copy + prefix + 0x10) *= softness;
    MEM32(sp + 4) = copy;
    lifted();
    MEM32(sp + 4) = original;
}
static void shadow_fit(void (*lifted)(void), uint32_t range_offset, uint32_t weight_offset)
{
    float factor = ss_boa_get(BOA_SHADOW_DISTANCE) / 100.0f;
    if (factor == 1.0f) { lifted(); return; }
    uint32_t self = g_ecx;
    float range = MEMF(self + range_offset), w = MEMF(self + weight_offset);
    int n = (int)MEM32(self + 0x370);
    if (!(range > 4.0f * factor && n >= 2 && n <= 4 && w > 0 && w < 1)) { lifted(); return; }
    double t = 1.0 / n, title = range / factor;
    double keep = w * pow(title, t) + (1.0 - w) * (1.0 + (title - 1.0) * t);
    double linear = 1.0 + (range - 1.0) * t, logarithmic = pow(range, t);
    if (linear - logarithmic > 1e-3)
        MEMF(self + weight_offset) = (float)fmax(w, fmin(0.98, (linear - keep) / (linear - logarithmic)));
    lifted();
    MEMF(self + weight_offset) = w;
}
void ss_boa_shadow_high_fit(void (*lifted)(void)) { shadow_fit(lifted, 0xF04, 0xF0C); }
void ss_boa_shadow_medium_fit(void (*lifted)(void)) { shadow_fit(lifted, 0xA94, 0xA9C); }
void ss_boa_shadow_high_setup(void (*lifted)(void)) { shadow_record(lifted, 1); }
void ss_boa_shadow_medium_setup(void (*lifted)(void)) { shadow_record(lifted, 1); }
void ss_boa_shadow_high_compare(void (*lifted)(void)) { shadow_record(lifted, 0); }
void ss_boa_shadow_medium_compare(void (*lifted)(void)) { shadow_record(lifted, 0); }
