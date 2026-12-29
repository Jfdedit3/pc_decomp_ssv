/* The five converted loose effects use the game's existing FMOD system and
 * file callbacks. No second output device, mixer, decoder or audio thread.
 * Own interpretation: use the authored HUD category for announcements; add
 * the two missing blue impacts to the six PC variations in an eight-way cycle.
 * Spatial attributes come from the PC CreateSound3D parameter matrix. */
#include "ss_modes_pcm.h"
int ss_modes_has_effects(void);
FILE *ss_modes_effect_file(const char *name, uint8_t **packed);
static pthread_mutex_t effects_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t effects_system, effects_group, effects_mem;
static uint32_t effects_sound[5], effects_channel[5];
/* The five Sound handles last for the lifetime of the game's mixer. Their
 * PCM must outlive every voice, including overlapping barrel impacts. */
static uint32_t effects_storage[5];
static unsigned effects_probe[5], effects_intro;
static _Atomic unsigned effects_blue;
static int effects_tried, effects_was_playing;
static const char *const effect_names[] = {
    "3wavesleft", "kingoftheair_intro", "nemesisrace_intro", "blue_barrel_8", "blue_barrel_9"
};

static void modes_effects_reset(void) { effects_intro = 0; }

static void modes_effects_menu(void)
{
    if (effects_tried || !ss_modes_has_effects()) return;
    /* 869ACE's object calls GetProject at vtable+30, exactly the public
     * FMOD_EventSystem_GetProject shim. Its parent is therefore EventSystem. */
    uint32_t event_system = read_ptr(read_ptr(0xd84e20) + 4);
    if (!event_system) return;
    if (!effects_mem) effects_mem = void_galloc(1024);
    if (!effects_mem) return;
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    uint32_t args[] = {event_system, effects_mem};
    uint32_t result = void_call_guest(0x04188d90, 2, args, 1);
    effects_system = MEM32(effects_mem);
    if (result || !effects_system) goto out;
    snprintf((char *)GPTR(effects_mem + 16), 128, "master/HUD");
    uint32_t category_args[] = {event_system, effects_mem + 16, effects_mem + 144};
    result = void_call_guest(0x04188e70, 3, category_args, 1);
    if (result || !MEM32(effects_mem + 144)) {
        snprintf((char *)GPTR(effects_mem + 16), 128, "HUD");
        result = void_call_guest(0x04188e70, 3, category_args, 1);
    }
    if (!result && MEM32(effects_mem + 144)) {
        uint32_t group_args[] = {MEM32(effects_mem + 144), effects_mem + 148};
        if (!void_call_guest(0x041898a0, 2, group_args, 1)) effects_group = MEM32(effects_mem + 148);
    }
    if (!effects_group) { void_log("[modes] effect HUD mixer group unavailable"); goto out; }
    effects_tried = 1;
    for (unsigned i = 0; i < 5; ++i) {
        /* Loading these as ordinary samples used 4.08 MiB of the 9.75 MiB
         * FMOD heap. The player's six-channel engine could then fail to
         * start (playDSP 44) when a race with opponents loaded. */
        uint8_t *packed;
        FILE *file = ss_modes_effect_file(effect_names[i], &packed);
        const uint32_t info = effects_mem + 640;
        uint32_t pcm = modes_pcm_load(file, i < 3 ? 2 : 1, &effects_storage[i], (uint32_t *)GPTR(info));
        if (file) fclose(file);
        free(packed);
        if (!pcm) {
            void_log("[modes] effect %s invalid or unavailable PCM", effect_names[i]);
            continue;
        }
        MEM32(effects_mem + 152) = 0;
        /* OPENMEMORY_POINT | OPENRAW with the original 2D/3D sample flags. */
        uint32_t sound_args[] = {effects_system, pcm, i < 3 ? 0x10001148 : 0x10001150, info, effects_mem + 152};
        result = void_call_guest(0x10001fee, 5, sound_args, 1);
        if (!result) effects_sound[i] = MEM32(effects_mem + 152);
        if (!effects_sound[i]) {
            void_gfree(effects_storage[i]);
            effects_storage[i] = 0;
        }
        void_log("[modes] effect %s load %u sound %08x", effect_names[i], result, effects_sound[i]);
        if (effects_sound[i]) {
            uint32_t defaults[] = {effects_sound[i], effects_mem + 608, effects_mem + 612, effects_mem + 616, effects_mem + 620};
            result = void_call_guest(0x100029a0, 5, defaults, 1);
            unsigned priority = i < 3 ? ss_modes_tuning.announcement_priority : ss_modes_tuning.impact_priority;
            if (!result) {
                uint32_t set[] = {effects_sound[i], MEM32(effects_mem + 608), MEM32(effects_mem + 612), MEM32(effects_mem + 616), priority};
                result = void_call_guest(0x1000296c, 5, set, 1);
            }
            void_log("[modes] effect %s priority %u result %u", effect_names[i], priority, result);
        }
    }
out:
    g_eax = eax; g_ecx = ecx; g_edx = edx;
}

static int modes_effects_play(unsigned effect, const float *position)
{
    if (effect >= 5 || !effects_sound[effect] || !effects_group) return 0;
    pthread_mutex_lock(&effects_lock);
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    MEM32(effects_mem + 152) = 0;
    uint32_t args[] = {effects_system, UINT32_MAX, effects_sound[effect], 1, effects_mem + 152};
    uint32_t result = void_call_guest(0x10002195, 5, args, 1);
    uint32_t channel = MEM32(effects_mem + 152);
    int ok = !result && channel;
    if (ok) {
        uint32_t priority[] = {channel, effect < 3 ? ss_modes_tuning.announcement_priority : ss_modes_tuning.impact_priority};
        ok = !void_call_guest(0x10002f6a, 2, priority, 1);
        uint32_t group[] = {channel, effects_group};
        if (ok) ok = !void_call_guest(0x10003008, 2, group, 1);
        if (ok && position) {
            memcpy(GPTR(effects_mem + 160), position, 12);
            memset(GPTR(effects_mem + 176), 0, 12);
            uint32_t spatial[] = {channel, effects_mem + 160, effects_mem + 176};
            ok = !void_call_guest(0x1000303e, 3, spatial, 1);
            uint32_t range[3] = {channel};
            memcpy(range + 1, &ss_modes_tuning.impact_min_distance, 4);
            memcpy(range + 2, &ss_modes_tuning.impact_max_distance, 4);
            if (ok) ok = !void_call_guest(0x10003062, 3, range, 1);
        }
        uint32_t paused[] = {channel, 0};
        if (ok) ok = !void_call_guest(0x10002d4e, 2, paused, 1);
        if (!ok) void_call_guest(0x10002d3c, 1, &channel, 1);
    }
    if (ok) { effects_channel[effect] = channel; effects_probe[effect] = 60; }
    void_log("[modes] effect %s play %d channel %08x", effect_names[effect], ok, channel);
    g_eax = eax; g_ecx = ecx; g_edx = edx;
    pthread_mutex_unlock(&effects_lock);
    return ok;
}

static void modes_effects_tick(void)
{
    if (!effects_system && !active && !survival && !onslaught_active) return;
    uint32_t world = read_ptr(0xd5a1c8), logic = read_ptr(world + 0xe4);
    int playing = (active || survival || onslaught_active) && local_setup(0xd62108) &&
        logic && MEM32(logic + 16) == 6;
    if (playing && !effects_intro) {
        effects_intro = 1;
        if (survival) modes_effects_play(2, NULL);
        else if (onslaught_active) modes_effects_play(1, NULL);
    }
    if (!effects_system) return;
    pthread_mutex_lock(&effects_lock);
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    uint32_t hud = read_ptr(0xd5a170), hud_state = hud ? MEM32(hud + 8) : 0;
    int paused = hud_state == 2 || hud_state == 3;
    for (unsigned i = 0; i < 5; ++i) {
        uint32_t channel = effects_channel[i];
        if (!channel) continue;
        if (effects_was_playing && !playing) {
            void_call_guest(0x10002d3c, 1, &channel, 1);
            effects_channel[i] = 0; continue;
        }
        uint32_t pause_args[] = {channel, paused};
        void_call_guest(0x10002d4e, 2, pause_args, 1);
        if (!playing || !effects_probe[i]) continue;
        --effects_probe[i];
        uint32_t wave[] = {channel, effects_mem + 256, 64, 0};
        uint32_t result = void_call_guest(0x100032b9, 4, wave, 1);
        double sum = 0; float peak = 0;
        if (!result) for (unsigned n = 0; n < 64; ++n) {
            float value = MEMF(effects_mem + 256 + 4*n);
            if (isfinite(value)) { sum += value * (double)value; peak = fmaxf(peak, fabsf(value)); }
        }
        if (peak > 0) {
            effects_probe[i] = 0;
            void_log("[modes] effect mixer %s channel %08x rms %.8f peak %.8f", effect_names[i], channel, sqrt(sum/64), peak);
        } else if (!effects_probe[i]) void_log("[modes] effect mixer %s no signal, result %u", effect_names[i], result);
    }
    effects_was_playing = playing;
    g_eax = eax; g_ecx = ecx; g_edx = edx;
    pthread_mutex_unlock(&effects_lock);
}

void ss_modes_blue_impact(void (*lifted)(void))
{
    if (!survival || !local_setup(0xd62108)) { lifted(); return; }
    uint32_t handle = MEM32(g_esp + 4), name = MEM32(g_esp + 8), params = MEM32(g_esp + 12);
    const char *event = name ? (const char *)GPTR(name) : "";
    int blue = 0;
    for (const char *p = event; *p; ++p) if (!strcasecmp(p, "BarrelCollision_Blue")) { blue = 1; break; }
    if (!handle || !name || !params ||
        !void_vm_readable(params, 0xc0) || !blue) {
        lifted(); return;
    }
    unsigned variation = atomic_fetch_add(&effects_blue, 1) % 8;
    if (variation < 6) { lifted(); return; }
    float position[3]; memcpy(position, GPTR(params + 0xb4), 12);
    for (unsigned i = 0; i < 3; ++i) if (!isfinite(position[i]) || fabsf(position[i]) > 100000) { lifted(); return; }
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    if (!modes_effects_play(variation - 3, position)) { lifted(); return; }
    /* The original collision is a one-shot, so a null native SoundHandle is
     * the same valid return the factory uses when sound is disabled. */
    void_call_guest_this(0x78fc70, handle, 0, NULL);
    MEM32(handle) = 0;
    g_eax = handle; g_ecx = ecx; g_edx = edx; g_esp += 24;
    (void)eax;
}
