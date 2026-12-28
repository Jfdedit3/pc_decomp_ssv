/* copied from crashday/android/host/hooks.c 2026-12-05, adapted for split_second_pc */
/* Android has no Windows desktop hook chain. Report installation failure so
 * callers keep their ordinary window/DirectInput path without a fake handle. */
#include "host.h"
#include <stdatomic.h>

static uint32_t unavailable_hook(void)
{
    void_set_last_error(ERROR_NOT_SUPPORTED_);
    return 0;
}

WINAPI_EXPORT("user32.dll", SetWindowsHookExA, 4) { return unavailable_hook(); }
WINAPI_EXPORT("user32.dll", SetWindowsHookExW, 4) { return unavailable_hook(); }

WINAPI_EXPORT("user32.dll", UnhookWindowsHookEx, 1)
{
    void_set_last_error(1404); /* ERROR_INVALID_HOOK_HANDLE: no hook was installed. */
    return 0;
}

WINAPI_EXPORT("user32.dll", CallNextHookEx, 4)
{
    /* An empty chain returns zero and preserves LastError, including nCode<0. */
    return 0;
}

/* Verified against the shipped FMOD Ex 4.28.9 and Bink 1.9e images. */
#include "ss_audio.h"
static int ss_audio_entry_body(uint32_t va);
/* Called straight from lifted FMOD/Bink code (no thunk): audio host state takes the host lock (parallel-guest). */
int ss_audio_entry(uint32_t va)
{
    if (!void_parallel_guest()) return ss_audio_entry_body(va);
#if SS_PARALLEL_GUEST_BUILD
    extern const char *void_trace_site(const char *);
    const char *trace_previous = void_trace_site("ss_audio_entry");
#endif
    void_host_lock();
    int handled = ss_audio_entry_body(va);
    void_host_unlock();
#if SS_PARALLEL_GUEST_BUILD
    void_trace_site(trace_previous);
#endif
    return handled;
}

static int ss_audio_entry_body(uint32_t va)
{
    switch (va) {
    case 0x1004B527u: { /* exported setSpeakerMode(System*, mode), ret 8 */
        uint32_t requested = ARG(1);
        const char *stereo = getenv("SS_FMOD_STEREO");
        if (stereo && !strcmp(stereo, "1")) MEM32(g_esp + 8) = 2; /* FMOD_SPEAKERMODE_STEREO */
        void_log("[ss-audio] setSpeakerMode requested=%u effective=%u", requested, ARG(1));
        return 0;
    }
    case 0x1004B389u: {
        uint32_t requested = ARG(1);
        MEM32(g_esp + 8) = ss_audio_software_channels(requested);
        void_log("[ss-audio] setSoftwareChannels requested=%u effective=%u", requested, ARG(1)); return 0;
    }
    case 0x1004B3D1u:
        MEM32(g_esp + 8) = ss_audio_mixer_rate();
        void_log("[ss-audio] setSoftwareFormat rate=%u format=%u channels=%u input=%u resampler=%u",
            ARG(1), ARG(2), ARG(3), ARG(4), ARG(5)); return 0;
    case 0x1004B434u:
        void_log("[ss-audio] setDSPBufferSize length=%u count=%u", ARG(1), ARG(2)); return 0;
    case 0x100352C8u: ss_fmod_description(); return 1;
    case 0x1002B529u: /* cdecl autodetect: prohibit the WASAPI probe. */
        if (ARG(0)) MEM32(ARG(0)) = 6;
        g_eax = 0; g_esp += 4; return 1;
    case 0x10024C6Cu: /* SystemI::setOutput(this, type), including explicit WASAPI. */
        MEM32(g_esp + 4) = 6; return 0;
    case 0x18011BE0u: ss_bink_open_sound(); return 1;
    case 0x1800CEA0u: /* Force our opener even if the caller supplied another backend. */
        MEM32(g_esp + 4) = 0x18011BE0u; return 0;
    default: return 0;
    }
}

/* Once per API/result, shared by C and C++ exports; no successful-call logging. */
void ss_fmod_result(uint32_t api, uint32_t result)
{
    static const char *const names[] = {"createDSP", "createSound", "playSound", "playDSP", "createStream", "createDSPByType"};
    static _Atomic uint32_t seen[6][5];
    if (!result || api >= 6) return;
    uint32_t slot = result < 128 ? result : 128;
    uint32_t bit = 1u << (slot % 32);
    if (!(atomic_fetch_or_explicit(&seen[api][slot / 32], bit, memory_order_relaxed) & bit))
        void_log("[ss-audio] %s failed result=%u (once per API/result)", names[api], result);
}
