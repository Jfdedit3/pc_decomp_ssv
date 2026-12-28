/* FMOD order: front L/R, centre, LFE, rear L/R, side L/R. */
#ifndef SS_FMOD_DOWNMIX_H
#define SS_FMOD_DOWNMIX_H
#include <stdint.h>
#ifndef SS_FMOD_FOLD_GAIN
#define SS_FMOD_FOLD_GAIN .475f
#endif
#define SS_FMOD_LIMIT_FRAMES 1024u
struct ss_fmod_limiter { float gain; uint32_t limited, deep, boundary_attacks; };
static inline void ss_fmod_limiter_reset(struct ss_fmod_limiter *s)
{
    s->gain = 1.f; s->limited = s->deep = s->boundary_attacks = 0;
}
/* Producer only: <=1024 frames, >=8 kHz, stereo floats in PCM16 units.
 * Each 2-ms segment knows the following segment's peak. Its endpoints stay
 * below both ceilings, so a linear ramp cannot clip between measured peaks.
 * An unpredictable peak in the first segment requires immediate attenuation;
 * guaranteeing continuity there would require latency or permanent headroom. */
static inline void ss_fmod_limiter_block_gains(struct ss_fmod_limiter *s, float *pcm, uint32_t frames, uint32_t rate, float *gains)
{
    float ceiling[64];
    uint32_t span = rate / 500u, segments = (frames + span - 1) / span;
    s->limited = s->deep = s->boundary_attacks = 0;
    for (uint32_t k = 0; k < segments; ++k) {
        uint32_t end = (k + 1) * span; if (end > frames) end = frames;
        float peak = 0.f;
        for (uint32_t i = k * span * 2; i < end * 2; ++i) {
            float v = pcm[i] < 0.f ? -pcm[i] : pcm[i];
            if (v > peak) peak = v;
        }
        peak *= SS_FMOD_FOLD_GAIN;
        ceiling[k] = peak > 32760.f ? 32760.f / peak : 1.f;
    }
    float gain = s->gain, release = 1.f / (.150f * rate);
    for (uint32_t k = 0; k < segments; ++k) {
        uint32_t start = k * span, end = start + span; if (end > frames) end = frames;
        if (gain > ceiling[k]) { if (!k) ++s->boundary_attacks; gain = ceiling[k]; }
        float target = gain + (1.f - gain) * release * (end - start);
        if (target > .99999f) target = 1.f;
        if (target > ceiling[k]) target = ceiling[k];
        if (k + 1 < segments && target > ceiling[k + 1]) target = ceiling[k + 1];
        float step = (target - gain) / (end - start);
        for (uint32_t i = start; i < end; ++i) {
            float g = gain + step * (i - start + 1);
            if (g > ceiling[k]) g = ceiling[k];
            if (g < .99999f) ++s->limited;
            if (g < .70794578f) ++s->deep;
            g *= SS_FMOD_FOLD_GAIN;
            if (gains) gains[i] = g;
            pcm[2*i] *= g; pcm[2*i+1] *= g;
        }
        gain = target;
    }
    s->gain = gain;
}
static inline void ss_fmod_limiter_block(struct ss_fmod_limiter *s, float *pcm, uint32_t frames, uint32_t rate)
{
    ss_fmod_limiter_block_gains(s, pcm, frames, rate, 0);
}
static inline void ss_fmod_fold_stereo(const int16_t *src, unsigned channels, float *left, float *right)
{
    float l = src[0], r = channels > 1 ? src[1] : l;
    if (channels > 2) { l += .7071f * src[2]; r += .7071f * src[2]; }
    /* -10 dB to each front retains LFE-only impacts without dominating. */
    if (channels > 3) { l += .31622777f * src[3]; r += .31622777f * src[3]; }
    for (unsigned c = 4; c + 1 < channels; c += 2) {
        l += .7071f * src[c]; r += .7071f * src[c + 1];
    }
    *left = l; *right = r;
}
#endif
