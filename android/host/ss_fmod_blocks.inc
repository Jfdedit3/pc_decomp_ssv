/* Whole-block kernels for the small loops of FMOD's mixer: biquad, volume mix, linear resampler, PCM16, memset.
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
/* Six-channel recursive filter, after the existing bounded filter-domain guard. */
int ss_fmod_recursive6_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{
    unsigned char *o = object;
    if (!(dsp_switches() >> DSP_RECURSIVE6 & 1) || channels != 6 || (o[36] & 63) != 63) return 0;
    const double b0 = loadf(o + 0x24C), a1 = loadf(o + 0x250), a2 = loadf(o + 0x254);
    const double b1 = loadf(o + 0x258), b2 = loadf(o + 0x25C), c1 = loadf(o + 0x260), c2 = loadf(o + 0x264);
    const double d1 = loadf(o + 0x268), d2 = loadf(o + 0x26C);
    const float initial_bias = *bias_state;
    for (unsigned c = 0; c < 6; c += 2) {
        float32x2x4_t h = vld4_f32((const float *)(o + 0x14C + 16*c));
        float64x2_t x1 = vcvt_f64_f32(h.val[0]), x2 = vcvt_f64_f32(h.val[1]);
        float64x2_t y1 = vcvt_f64_f32(h.val[2]), y2 = vcvt_f64_f32(h.val[3]);
        float64x2_t bias = vdupq_n_f64(initial_bias);
        for (uint32_t i = 0; i < frames; ++i) {
            float64x2_t x = vaddq_f64(vcvt_f64_f32(vld1_f32(in + 6*i + c)), bias);
            x = vfmsq_n_f64(vfmsq_n_f64(vmulq_n_f64(x, b0), x1, a1), x2, a2);
            const float64x2_t sx = vcvt_f64_f32(vcvt_f32_f64(x));
            float64x2_t y = vfmaq_n_f64(vmulq_n_f64(x1, b1), x2, b2);
            y = vfmsq_n_f64(vfmsq_n_f64(y, y1, c1), y2, c2);
            const float64x2_t sy = vcvt_f64_f32(vcvt_f32_f64(y));
            const float64x2_t sz = vcvt_f64_f32(vcvt_f32_f64(vfmaq_n_f64(vmulq_n_f64(y1, d1), y2, d2)));
            const float64x2_t sum = vaddq_f64(sx, sy);
            x2 = x1; x1 = sx; y2 = y1; y1 = vcvt_f64_f32(vcvt_f32_f64(sum));
            vst1_f32(out + 6*i + c, vcvt_f32_f64(vaddq_f64(sum, sz)));
            bias = vnegq_f64(bias);
        }
        h.val[0] = vcvt_f32_f64(x1); h.val[1] = vcvt_f32_f64(x2);
        h.val[2] = vcvt_f32_f64(y1); h.val[3] = vcvt_f32_f64(y2);
        vst4_f32((float *)(o + 0x14C + 16*c), h);
    }
    *bias_state = frames & 1 ? -initial_bias : initial_bias;
    return 1;
}

/* Parametric EQ's six-channel full-mask path toggles one shared bias per frame. */
int ss_fmod_eq6_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{
    unsigned char *o = object;
    if (!(dsp_switches() >> DSP_EQ6 & 1) || channels != 6 || (o[36] & 63) != 63 || !frames || frames > 16384 ||
        loadf(o + 316) != loadf(o + 304) || loadf(o + 320) != loadf(o + 308) || loadf(o + 324) != loadf(o + 312)) return 0;
    uintptr_t src = (uintptr_t)in, dst = (uintptr_t)out, obj = (uintptr_t)object;
    size_t bytes = (size_t)frames * 24;
    if ((src != dst && src < dst + bytes && dst < src + bytes) ||
        (obj < src + bytes && src < obj + 608) || (obj < dst + bytes && dst < obj + 608)) return 0;
    if (!ss_fmod_finite_buffer(in, frames * 6, 1e10f) || !ss_fmod_finite_buffer(o + 328, 12, 1e10f) ||
        !ss_fmod_finite_buffer(o + 456, 12, 1e10f) || !ss_fmod_finite_buffer(o + 584, 6, 1e10f) ||
        !ss_fmod_finite_buffer(bias_state, 1, 1e10f) || fabsf(loadf(o + 584)) < 1e-10f) return 0;
    const double gain = (float)(1.0 / (double)loadf(o + 584)), a1 = loadf(o + 588), a2 = loadf(o + 592);
    const double b0 = loadf(o + 596), b1 = loadf(o + 600), b2 = loadf(o + 604);
    if (!bounded_poles(a1 * gain, a2 * gain) || (fabs(b0) + fabs(b1) + fabs(b2)) * fabs(gain) > 8) return 0;
    float b = *bias_state;
    for (unsigned c = 0; c < 6; c += 2) {
        float32x2x2_t xs = vld2_f32((const float *)(o + 328 + 8*c)), ys = vld2_f32((const float *)(o + 456 + 8*c));
        float64x2_t x1 = vcvt_f64_f32(xs.val[0]), x2 = vcvt_f64_f32(xs.val[1]);
        float64x2_t y1 = vcvt_f64_f32(ys.val[0]), y2 = vcvt_f64_f32(ys.val[1]);
        float32x2_t bias = vdup_n_f32(b);
        for (uint32_t i = 0; i < frames; ++i) {
            float64x2_t x = vcvt_f64_f32(vadd_f32(vld1_f32(in + 6*i + c), bias));
            float64x2_t t = vfmaq_n_f64(vfmaq_n_f64(vmulq_n_f64(x, b0), x1, b1), x2, b2);
            float32x2_t y = vcvt_f32_f64(vmulq_n_f64(vfmsq_n_f64(vfmsq_n_f64(t, y1, a1), y2, a2), gain));
            vst1_f32(out + 6*i + c, y);
            x2 = x1; x1 = x; y2 = y1; y1 = vcvt_f64_f32(y); bias = vneg_f32(bias);
        }
        xs.val[0] = vcvt_f32_f64(x1); xs.val[1] = vcvt_f32_f64(x2);
        ys.val[0] = vcvt_f32_f64(y1); ys.val[1] = vcvt_f32_f64(y2);
        vst2_f32((float *)(o + 328 + 8*c), xs); vst2_f32((float *)(o + 456 + 8*c), ys);
    }
    *bias_state = frames & 1 ? -b : b;
    return 1;
}

/* sub_10051CD0: cdecl(pcm16 destination, floats, samples, destination stride,
 * source stride, scale). SSE truncates, then packs with saturation. */
int ss_fmod_pcm16_block(void *guest, const void *args)
{
    unsigned char *m = guest;
    uint32_t dst = arg_u32(args, 1), src = arg_u32(args, 2), n = arg_u32(args, 3);
    uint32_t ds = arg_u32(args, 4), is = arg_u32(args, 5);
    if (!n || n > 131072 || !ds || ds > 16 || !is || is > 16) return 0;
    uint64_t sn = 4ull * is * (n - 1) + 4, dn = 2ull * ds * (n - 1) + 2;
    if (((uint64_t)src + sn) >> 32 || ((uint64_t)dst + dn) >> 32 || !apart(src, sn, dst, dn)) return 0;
    const float scale = loadf((const unsigned char *)args + 24);
    const float32x4_t limit = vdupq_n_f32(0x1p31f);
    for (uint32_t at = 0; at < n; at += 4) {
        uint32_t count = n - at < 4 ? n - at : 4;
        float32x4_t x;
        if (is == 1 && count == 4) x = vld1q_f32((const float *)(m + src + 4ull * at));
        else {
            float v[4] = {0};
            for (unsigned j = 0; j < count; ++j) v[j] = loadf(m + src + 4ull * is * (at + j));
            x = vld1q_f32(v);
        }
        x = vmulq_n_f32(x, scale);
        uint32x4_t valid = vcltq_f32(vabsq_f32(x), limit);
        int32x4_t words = vbslq_s32(valid, vcvtq_s32_f32(x), vdupq_n_s32(INT32_MIN));
        int16x4_t packed = vqmovn_s32(words);
        if (ds == 1 && count == 4) vst1_s16((int16_t *)(m + dst + 2ull * at), packed);
        else {
            int16_t v[4]; vst1_s16(v, packed);
            for (unsigned j = 0; j < count; ++j) memcpy(m + dst + 2ull * ds * (at + j), v + j, 2);
        }
    }
    return 1;
}

/* thiscall(destination, source, output channels, input channels, frames).
 * The existing adapter has already checked finite inputs, levels and non-overlap.
 * Rows are output channels. Keep x87's float spills and the SSE mono path distinct. */
int ss_fmod_matrix6_block(void *guest, uint32_t object, const void *args)
{
    unsigned char *m = guest, *s = m + object;
    uint32_t dst = arg_u32(args, 1), src = arg_u32(args, 2), no = arg_u32(args, 3);
    uint32_t ni = arg_u32(args, 4), frames = arg_u32(args, 5);
    uint16_t rows, cols, ramp;
    memcpy(&rows, s + 0x24, 2); memcpy(&cols, s + 0x26, 2); memcpy(&ramp, s + 0xF0, 2);
    if (!(dsp_switches() >> DSP_MATRIX6 & 1) || no != 6 || (ni != 1 && ni != 2 && ni != 6) || ramp ||
        rows != no || (cols != ni && cols != 6) || !frames || frames > 16384 || ((src | dst) & 3) ||
        !apart(src, 4ull * ni * frames, dst, 4ull * no * frames) ||
        !apart(object, 0x140, dst, 4ull * no * frames) ||
        ((uint64_t)src + 4ull * ni * frames) >> 32 || ((uint64_t)dst + 4ull * no * frames) >> 32 ||
        fabsf(loadf(s + 0xF4)) < .0001f) return 0;
    float levels[6][6] = {{0}};
    int identity = ni == 6 && loadf(s + 0xF4) == 1.0f;
    int silent = 1, column0 = ni == 6;
    for (unsigned o = 0; o < 6; ++o) {
        uint32_t cur = arg_u32(s + 0x68, o), target = arg_u32(s + 0x28, o);
        if (!cur || !target) return 0;
        if (!apart(cur, 4ull * ni, dst, 4ull * no * frames) ||
            !apart(target, 4ull * ni, dst, 4ull * no * frames)) return 0;
        for (unsigned i = 0; i < ni; ++i) {
            levels[o][i] = loadf(m + cur + 4 * i);
            if (levels[o][i] != 0.0f) silent = 0;
            float wanted = loadf(m + target + 4 * i);
            if (wanted != (o == i ? 1.0f : 0.0f)) identity = 0;
            if (i && wanted != 0.0f) column0 = 0;
        }
    }
    /* Column-zero targets select the original per-speaker diagonal helper. */
    if (column0 && !identity) return 0;
    if (silent) {
        /* Finite source times either signed zero adds nothing to nonzero or
         * +0 destinations. Reject -0 destinations to preserve its exact sign. */
        const uint32_t *p = (const uint32_t *)(m + dst);
        for (uint32_t i = 0; i < frames * 6; ++i) {
            uint32_t bits = p[i] & 0x7FFFFFFFu;
            if (p[i] == 0x80000000u || (bits && bits < 0x00800000u)) return 0;
        }
        return 1;
    }
    /* The original SSE diagonal helper derives its tail from EBP, not EDX.
     * Leave calls with a remainder to that exact lifted implementation. */
    unsigned prefix = dst & 15 ? 1u : 0u;
    if ((identity || ni == 1) && !(dst & 7) && (frames < prefix || ((frames - prefix) & 3))) return 0;
    /* Stereo's sparse shortcuts have a different sequence of spills. */
    if (ni == 2)
        for (unsigned o = 0; o < 6; ++o) for (unsigned i = 0; i < 2; ++i)
            if (fabsf(levels[o][i]) < .0001f) return 0;
    float *out = (float *)(m + dst); const float *in = (const float *)(m + src);
    if ((identity || ni == 1) && !(dst & 7)) {
        float v[6];
        for (unsigned o = 0; o < 6; ++o) v[o] = levels[o][identity ? o : 0];
        const float32x4_t v0 = vld1q_f32(v); const float32x2_t v1 = vld1_f32(v + 4);
        if (prefix) {
            for (unsigned o = 0; o < 6; ++o) out[o] = (float)((double)in[identity ? o : 0] * v[o] + out[o]);
            in += ni; out += 6; --frames;
        }
        for (; frames; --frames, in += ni, out += 6) {
            const float32x4_t x0 = identity ? vld1q_f32(in) : vdupq_n_f32(in[0]);
            const float32x2_t x1 = identity ? vld1_f32(in + 4) : vdup_n_f32(in[0]);
            vst1q_f32(out, vaddq_f32(vmulq_f32(x0, v0), vld1q_f32(out)));
            vst1_f32(out + 4, vadd_f32(vmul_f32(x1, v1), vld1_f32(out + 4)));
        }
        return 1;
    }
    for (unsigned o = 0; o < 6; o += 2) {
        const float *input = in; float *output = out + o;
#define LEVEL(i) vcvt_f64_f32(((float32x2_t){levels[o][i], levels[o+1][i]}))
        const float64x2_t c0 = LEVEL(0), c1 = LEVEL(1), c2 = LEVEL(2);
        const float64x2_t c3 = LEVEL(3), c4 = LEVEL(4), c5 = LEVEL(5);
#undef LEVEL
        const float32x2_t diagonal = {levels[o][o], levels[o+1][o+1]};
        if (identity || ni == 1) {
            const float64x2_t c = identity ? vcvt_f64_f32(diagonal) : c0;
            for (uint32_t n = 0; n < frames; ++n, input += ni, output += 6) {
                const float64x2_t x = identity ? vcvt_f64_f32(vld1_f32(input + o)) : vdupq_n_f64(input[0]);
                vst1_f32(output, vcvt_f32_f64(vfmaq_f64(vcvt_f64_f32(vld1_f32(output)), c, x)));
            }
        } else if (ni == 2) {
            for (uint32_t n = 0; n < frames; ++n, input += 2, output += 6) {
                float64x2_t y = vcvt_f64_f32(vld1_f32(output));
                y = vcvt_f64_f32(vcvt_f32_f64(vfmaq_n_f64(y, c0, input[0])));
                vst1_f32(output, vcvt_f32_f64(vfmaq_n_f64(y, c1, input[1])));
            }
        } else {
            for (uint32_t n = 0; n < frames; ++n, input += 6, output += 6) {
                float64x2_t sum = vcvt_f64_f32(vcvt_f32_f64(vmulq_n_f64(c0, input[0])));
#define ACC(c, i) sum = vcvt_f64_f32(vcvt_f32_f64(vfmaq_n_f64(sum, c, input[i])))
                ACC(c1, 1); ACC(c2, 2); ACC(c3, 3); ACC(c4, 4); ACC(c5, 5);
#undef ACC
                vst1_f32(output, vcvt_f32_f64(vaddq_f64(vcvt_f64_f32(vld1_f32(output)), sum)));
            }
        }
    }
    return 1;
}

/* sub_10055C82, two or six channels, all active; the caller has checked ss_fmod_filter_domain, so every value is finite.
 * float*float is exact in double: the fused operations round where the original rounds. */
int ss_fmod_biquad_stereo_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{
    unsigned char *s = object;
    if (!(dsp_switches() >> DSP_BIQUAD_BLOCK & 1) || (channels != 2 && channels != 6) || (s[0x24] & ((1u << channels) - 1)) != ((1u << channels) - 1)) return 0;
    if (channels == 6 && !(dsp_switches() >> DSP_BIQUAD6 & 1)) return 0;
    const float64x2_t b0 = vdupq_n_f64(loadf(s + 0x250)), b1 = vdupq_n_f64(loadf(s + 0x254)), b2 = vdupq_n_f64(loadf(s + 0x258));
    const float64x2_t a0 = vdupq_n_f64(loadf(s + 0x244)), a1 = vdupq_n_f64(loadf(s + 0x248)), a2 = vdupq_n_f64(loadf(s + 0x24C));
    const int divide = loadf(s + 0x244) != 1.0f;
    const float initial_bias = *bias_state;
    for (unsigned c = 0; c < channels; c += 2) {
    const float *pair_in = in + c; float *pair_out = out + c;
    float32x2_t bias = vdup_n_f32(initial_bias);
    float64x2_t x1 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x144 + 4 * c))), x2 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x184 + 4 * c)));
    float64x2_t y1 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x1C4 + 4 * c))), y2 = vcvt_f64_f32(vld1_f32((const float *)(s + 0x204 + 4 * c)));
    /* One frame; the newest values replace the oldest ones, so two steps with swapped names restore the order. */
#define BIQUAD(X1, X2, Y1, Y2) do { \
        const float64x2_t x0 = vcvt_f64_f32(vadd_f32(vld1_f32(pair_in), bias)); \
        float64x2_t v = vfmaq_f64(vmulq_f64(b1, X1), x0, b0); \
        v = vfmaq_f64(v, b2, X2); v = vfmsq_f64(v, a1, Y1); v = vfmsq_f64(v, a2, Y2); \
        if (divide) v = vdivq_f64(v, a0); \
        const float32x2_t y = vcvt_f32_f64(v); \
        vst1_f32(pair_out, y); pair_in += channels; pair_out += channels; \
        X2 = x0; Y2 = vcvt_f64_f32(y); bias = vneg_f32(bias); } while (0)
    for (uint32_t n = frames >> 1; n; --n) { BIQUAD(x1, x2, y1, y2); BIQUAD(x2, x1, y2, y1); }
    if (frames & 1) {
        BIQUAD(x1, x2, y1, y2);
        float64x2_t t = x1; x1 = x2; x2 = t;
        t = y1; y1 = y2; y2 = t;
    }
#undef BIQUAD
    vst1_f32((float *)(s + 0x144 + 4 * c), vcvt_f32_f64(x1)); vst1_f32((float *)(s + 0x184 + 4 * c), vcvt_f32_f64(x2));
    vst1_f32((float *)(s + 0x1C4 + 4 * c), vcvt_f32_f64(y1)); vst1_f32((float *)(s + 0x204 + 4 * c), vcvt_f32_f64(y2));
    vst1_lane_f32(bias_state, bias, 0);
    }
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
int ss_fmod_recursive6_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{ (void)object; (void)in; (void)out; (void)frames; (void)channels; (void)bias_state; return 0; }
int ss_fmod_eq6_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{ (void)object; (void)in; (void)out; (void)frames; (void)channels; (void)bias_state; return 0; }
int ss_fmod_pcm16_block(void *guest, const void *args) { (void)guest; (void)args; return 0; }
int ss_fmod_matrix6_block(void *guest, uint32_t object, const void *args)
{ (void)guest; (void)object; (void)args; return 0; }
int ss_fmod_biquad_stereo_block(void *object, const float *in, float *out, uint32_t frames, uint32_t channels, float *bias_state)
{
    (void)object; (void)in; (void)out; (void)frames; (void)channels; (void)bias_state;
    return 0;
}
int ss_fmod_mix_block(void *guest, const void *args, unsigned channels) { (void)guest; (void)args; (void)channels; return 0; }
int ss_fmod_resample_block(void *guest, const void *args, unsigned channels) { (void)guest; (void)args; (void)channels; return 0; }
#endif
