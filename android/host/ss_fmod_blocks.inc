/* Whole-block kernels for the small loops of FMOD's mixer: stereo biquad, volume mix, linear resampler, memset.
 * Included by ss_fmod_native_dsp.c. Each returns 1 if it did the call, 0 (nothing written) for the lifted body.
 * `guest` is the host address of guest address 0; `args` is the guest stack at the entry (return address first). */
static inline uint32_t arg_u32(const void *args, unsigned i) { uint32_t v; memcpy(&v, (const char *)args + 4 * i, 4); return v; }
static inline int apart(uint32_t a, uint64_t an, uint32_t b, uint64_t bn)
{
    return (uint64_t)a + an <= b || (uint64_t)b + bn <= a;
}

/* CRT memset (sub_100A09A0). */
int ss_fmod_memset(void *dst, uint32_t value, uint32_t size)
{
    if (!(dsp_switches() >> DSP_MEMSET & 1)) return 0;
    memset(dst, (int)(value & 255), size);
    return 1;
}

#ifdef __aarch64__
/* sub_10055C82, two channels, both active; the caller has checked ss_fmod_filter_domain, so every value is finite.
 * float*float is exact in double: the fused operations round where the original rounds. */
int ss_fmod_biquad_stereo_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{
    unsigned char *s = object;
    if (!(dsp_switches() >> DSP_BIQUAD_BLOCK & 1) || channels != 2 || (s[0x24] & 3) != 3) return 0;
    const float64x2_t b0 = vdupq_n_f64(loadf(s + 0x250)), b1 = vdupq_n_f64(loadf(s + 0x254)), b2 = vdupq_n_f64(loadf(s + 0x258));
    const float64x2_t a0 = vdupq_n_f64(loadf(s + 0x244)), a1 = vdupq_n_f64(loadf(s + 0x248)), a2 = vdupq_n_f64(loadf(s + 0x24C));
    const int divide = loadf(s + 0x244) != 1.0f;
    float32x2_t bias = vdup_n_f32(*bias_state);
    float64x2_t x1 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x144))), x2 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x184)));
    float64x2_t y1 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x1C4))), y2 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x204)));
    /* One frame; the newest values replace the oldest ones, so two steps with swapped names restore the order. */
#define BIQUAD(X1, X2, Y1, Y2) do { \
        const float64x2_t x0 = vcvt_f64_f32(vadd_f32(vld1_f32(in), bias)); \
        float64x2_t v = vfmaq_f64(vmulq_f64(b1, X1), x0, b0); \
        v = vfmaq_f64(v, b2, X2); v = vfmsq_f64(v, a1, Y1); v = vfmsq_f64(v, a2, Y2); \
        if (divide) v = vdivq_f64(v, a0); \
        const float32x2_t y = vcvt_f32_f64(v); \
        vst1_f32(out, y); in += 2; out += 2; \
        X2 = x0; Y2 = vcvt_f64_f32(y); bias = vneg_f32(bias); } while (0)
    for (uint32_t n = frames >> 1; n; --n) { BIQUAD(x1, x2, y1, y2); BIQUAD(x2, x1, y2, y1); }
    if (frames & 1) {
        BIQUAD(x1, x2, y1, y2);
        float64x2_t t = x1; x1 = x2; x2 = t;
        t = y1; y1 = y2; y2 = t;
    }
#undef BIQUAD
    vst1_f32((float *)(s + 0x144), vcvt_f32_f64(x1)); vst1_f32((float *)(s + 0x184), vcvt_f32_f64(x2));
    vst1_f32((float *)(s + 0x1C4), vcvt_f32_f64(y1)); vst1_f32((float *)(s + 0x204), vcvt_f32_f64(y2));
    vst1_lane_f32(bias_state, bias, 0);
    return 1;
}

/* cdecl(source, destination, frames, left, right): destination += source * volume; sub_1004DE9C takes stereo,
 * sub_1004DDE0 mono. The operand order is that of mulps/addps, so NaN payloads agree too. */
int ss_fmod_mix_block(void *guest, const void *args, unsigned channels)
{
    const uint32_t src = arg_u32(args, 1), dst = arg_u32(args, 2), frames = arg_u32(args, 3);
    if (frames > 65536 || ((src | dst) & 3) || ((uint64_t)src + 4ull * channels * frames) >> 32 || ((uint64_t)dst + 8ull * frames) >> 32 ||
        !((channels == 2 && src == dst) || apart(src, 4ull * channels * frames, dst, 8ull * frames))) return 0;
    const float *s = (const float *)((char *)guest + src);
    float *d = (float *)((char *)guest + dst);
    const float32x2_t v2 = vld1_f32((const float *)((const char *)args + 16));
    const float32x4_t v = vcombine_f32(v2, v2);
    uint32_t n = frames;
    if (channels == 2) {
        for (; n >= 8; n -= 8, s += 16, d += 16) {
            const float32x4_t s0 = vld1q_f32(s), s1 = vld1q_f32(s + 4), s2 = vld1q_f32(s + 8), s3 = vld1q_f32(s + 12);
            const float32x4_t d0 = vld1q_f32(d), d1 = vld1q_f32(d + 4), d2 = vld1q_f32(d + 8), d3 = vld1q_f32(d + 12);
            vst1q_f32(d, vaddq_f32(d0, vmulq_f32(s0, v))); vst1q_f32(d + 4, vaddq_f32(d1, vmulq_f32(s1, v)));
            vst1q_f32(d + 8, vaddq_f32(d2, vmulq_f32(s2, v))); vst1q_f32(d + 12, vaddq_f32(d3, vmulq_f32(s3, v)));
        }
        for (; n; --n, s += 2, d += 2) vst1_f32(d, vadd_f32(vld1_f32(d), vmul_f32(vld1_f32(s), v2)));
    } else {
        for (; n >= 8; n -= 8, s += 8, d += 16) {
            const float32x4_t s0 = vld1q_f32(s), s1 = vld1q_f32(s + 4);
            const float32x4_t d0 = vld1q_f32(d), d1 = vld1q_f32(d + 4), d2 = vld1q_f32(d + 8), d3 = vld1q_f32(d + 12);
            vst1q_f32(d, vaddq_f32(d0, vmulq_f32(vzip1q_f32(s0, s0), v))); vst1q_f32(d + 4, vaddq_f32(d1, vmulq_f32(vzip2q_f32(s0, s0), v)));
            vst1q_f32(d + 8, vaddq_f32(d2, vmulq_f32(vzip1q_f32(s1, s1), v))); vst1q_f32(d + 12, vaddq_f32(d3, vmulq_f32(vzip2q_f32(s1, s1), v)));
        }
        for (; n; --n, s += 1, d += 2) vst1_f32(d, vadd_f32(vld1_f32(d), vmul_f32(vld1_dup_f32(s), v2)));
    }
    return 1;
}

/* cdecl(output, frames, pcm16 input, position, step): linear interpolation to float; sub_10062404 stereo,
 * sub_10062220 mono. Position and step are 32.32 fixed point, fraction first. The weight is the upper 31 bits of the
 * fraction, converted with one rounding (scaling by a power of two is exact). */
int ss_fmod_resample_block(void *guest, const void *args, unsigned channels)
{
    unsigned char *m = guest;
    const uint32_t dst = arg_u32(args, 1), frames = arg_u32(args, 2), src = arg_u32(args, 3), shift = channels;
    uint32_t w[2];
    memcpy(w, m + arg_u32(args, 4), 8);
    uint64_t at = (uint64_t)((src >> shift) + w[1]) << 32 | w[0];
    memcpy(w, m + arg_u32(args, 5), 8);
    const uint64_t step = (uint64_t)w[1] << 32 | w[0];
    if (!frames || frames > 65536 || (dst & 3) || (int64_t)step >= INT64_C(1) << 40 || (int64_t)step <= -(INT64_C(1) << 40) ||
        at >> (64 - shift)) return 0;
    const int64_t last = (int64_t)(at + (uint64_t)(frames - 1) * step);
    if (last < 0) return 0;
    const uint64_t low = ((uint64_t)last < at ? (uint64_t)last : at) >> 32, high = ((uint64_t)last > at ? (uint64_t)last : at) >> 32;
    if ((high + 2) << shift >> 32 || ((uint64_t)dst + 4ull * channels * frames) >> 32 ||
        !apart((uint32_t)(low << shift), (high + 2 - low) << shift, dst, 4ull * channels * frames)) return 0;
    float *out = (float *)(m + dst);
    uint32_t n = frames;
    const uint32_t f = (uint32_t)at, df = (uint32_t)step;
    const uint32x4_t first = { f, f + df, f + 2 * df, f + 3 * df }, next = vdupq_n_u32(4 * df);
    uint32x4_t fraction = first;
    const float32x4_t one = vdupq_n_f32(1.0f);
    if (channels == 2) {
#define PAIR(i) vreinterpret_s32_s16(vld1_s16((const int16_t *)(m + (((at + (i) * step) >> 32) << 2))))
        for (; n >= 4; n -= 4, out += 8, at += 4 * step) {
            const float32x4_t b = vcvtq_n_f32_u32(vshrq_n_u32(fraction, 1), 31), a = vsubq_f32(one, b);
            const int32x2_t p0 = PAIR(0), p1 = PAIR(1), p2 = PAIR(2), p3 = PAIR(3);
            const float32x4_t a0 = vcvtq_n_f32_s32(vmovl_s16(vreinterpret_s16_s32(vzip1_s32(p0, p1))), 15);
            const float32x4_t b0 = vcvtq_n_f32_s32(vmovl_s16(vreinterpret_s16_s32(vzip2_s32(p0, p1))), 15);
            const float32x4_t a1 = vcvtq_n_f32_s32(vmovl_s16(vreinterpret_s16_s32(vzip1_s32(p2, p3))), 15);
            const float32x4_t b1 = vcvtq_n_f32_s32(vmovl_s16(vreinterpret_s16_s32(vzip2_s32(p2, p3))), 15);
            vst1q_f32(out, vaddq_f32(vmulq_f32(a0, vzip1q_f32(a, a)), vmulq_f32(b0, vzip1q_f32(b, b))));
            vst1q_f32(out + 4, vaddq_f32(vmulq_f32(a1, vzip2q_f32(a, a)), vmulq_f32(b1, vzip2q_f32(b, b))));
            fraction = vaddq_u32(fraction, next);
        }
        for (; n; --n, out += 2, at += step) {
            const float b = (float)(int32_t)((uint32_t)at >> 1) * 0x1p-31f, a = 1.0f - b;
            const float32x4_t p = vcvtq_n_f32_s32(vmovl_s16(vreinterpret_s16_s32(PAIR(0))), 15);
            vst1_f32(out, vadd_f32(vmul_n_f32(vget_low_f32(p), a), vmul_n_f32(vget_high_f32(p), b)));
        }
#undef PAIR
    } else {
#define PAIR(i) vreinterpret_s16_s32(vld1_dup_s32((const int32_t *)(m + (((at + (i) * step) >> 32) << 1))))
        for (; n >= 4; n -= 4, out += 4, at += 4 * step) {
            const float32x4_t b = vcvtq_n_f32_u32(vshrq_n_u32(fraction, 1), 31), a = vsubq_f32(one, b);
            const int16x8_t p = vreinterpretq_s16_s32(vcombine_s32(vzip1_s32(vreinterpret_s32_s16(PAIR(0)), vreinterpret_s32_s16(PAIR(1))),
                                                                  vzip1_s32(vreinterpret_s32_s16(PAIR(2)), vreinterpret_s32_s16(PAIR(3)))));
            /* p: current and next sample of four frames */
            const int32x4_t q = vreinterpretq_s32_s16(p);
            const float32x4_t s0 = vcvtq_n_f32_s32(vshrq_n_s32(vshlq_n_s32(q, 16), 16), 15), s1 = vcvtq_n_f32_s32(vshrq_n_s32(q, 16), 15);
            vst1q_f32(out, vaddq_f32(vmulq_f32(s0, a), vmulq_f32(s1, b)));
            fraction = vaddq_u32(fraction, next);
        }
        for (; n; --n, ++out, at += step) {
            const float b = (float)(int32_t)((uint32_t)at >> 1) * 0x1p-31f, a = 1.0f - b;
            int16_t p[2];
            memcpy(p, m + ((at >> 32) << 1), 4);
            *out = (float)p[0] * 0x1p-15f * a + (float)p[1] * 0x1p-15f * b;
        }
#undef PAIR
    }
    w[0] = (uint32_t)at; w[1] = (uint32_t)(at >> 32) - (src >> shift);
    memcpy(m + arg_u32(args, 4), w, 8);
    return 1;
}
#else
int ss_fmod_biquad_stereo_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{
    (void)object; (void)in; (void)out; (void)frames; (void)channels; (void)bias_state;
    return 0;
}
int ss_fmod_mix_block(void *guest, const void *args, unsigned channels) { (void)guest; (void)args; (void)channels; return 0; }
int ss_fmod_resample_block(void *guest, const void *args, unsigned channels) { (void)guest; (void)args; (void)channels; return 0; }
#endif
