/* Six-channel reverb (sub_1006C4AC), eight delay paths, no parameter
 * change inside the block. Included by ss_fmod_native_dsp.c.
 *
 * The lifted code handles one frame at a time and keeps every value in guest memory. All delay lines run downwards
 * and are longer than a few frames, so the frames of a chunk do not depend on each other except in the one-pole
 * filters: the rest is computed four frames at once, the path filters eight paths at once.
 *
 * Same results as the lifted model (double arithmetic, float stores):
 *  - a float times a float is exact in double, so a*b+c with one double rounding is a fused operation;
 *  - a float result of one product or one sum of floats equals the single-precision operation (53 >= 2*24+2);
 *  - everything else is computed in double and rounded to float exactly where the original stores a float.
 * Vector lanes hold frames in memory order, that is backwards in time. */
#ifdef __aarch64__

/* Read and write positions: main line write, reflection tap, path taps, two all-passes (write, read), early line
 * write, early taps, then path read, path write and path output. */
enum { RV6_MW, RV6_MQ, RV6_MT, RV6_AW = RV6_MT + 8, RV6_AR = RV6_AW + 2, RV6_EW = RV6_AR + 2, RV6_ET, RV6_PR = RV6_ET + 7,
       RV6_PW = RV6_PR + 8, RV6_PO = RV6_PW + 8, RV6_STREAMS = RV6_PO + 8 };

struct reverb6 {
    float *ring[RV6_STREAMS];
    uint32_t at[RV6_STREAMS], mask[RV6_STREAMS];
    float *down, *state, *scratch, *out;
    const float *in;
    double a, ia, b, g, dry;
    float d, e, c;
    int shelf;
    uint32_t channels, channel_mask;
    double k[8], damp[8], keep[8];
    double shelf_c[5];
    float low[2], shelf_s[2];
};

static inline int rv6_stream_used(const struct reverb6 *r, unsigned i)
{
    if (i < RV6_PO) return 1;
    unsigned path = i - RV6_PO;
    return path < (8 / r->channels) * r->channels && (r->channel_mask >> (path % r->channels) & 1);
}

static inline uint32_t rv6_u32(const unsigned char *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline double rv6_fma(double a, double b, double c) { return __builtin_fma(a, b, c); }
#define RVF(off) loadf(o + (off))
#define RVU(off) rv6_u32(o + (off))

/* Object offset of every position. */
static uint32_t rv6_offset(unsigned i)
{
    return i == RV6_MW ? 0x4C4 : i < RV6_AW ? 0x4C8 + 4 * (i - RV6_MQ) : i < RV6_AR ? 0x59C + 4 * (i - RV6_AW) :
           i < RV6_EW ? 0x5A4 + 4 * (i - RV6_AR) : i < RV6_PR ? 0x554 + 4 * (i - RV6_EW) : i < RV6_PW ? 0x3DC + 4 * (i - RV6_PR) :
           i < RV6_PO ? 0x3BC + 4 * (i - RV6_PW) : 0x41C + 4 * (i - RV6_PO);
}

/* Two one-pole low passes and the optional shelf. */
static inline __attribute__((always_inline)) float rv6_filter(struct reverb6 *r, float x, int shelf)
{
    float x1 = (float)rv6_fma(r->ia, (double)r->low[0], r->a * (double)x);
    float x2 = (float)rv6_fma(r->ia, (double)r->low[1], (double)x1 * r->a);
    r->low[0] = x1; r->low[1] = x2;
    if (!shelf) return x2;
    float t = (float)rv6_fma(r->shelf_c[0], (double)x2, (double)r->shelf_s[0]);
    double v = rv6_fma(r->shelf_c[1], (double)x2, (double)r->shelf_s[1]);
    r->shelf_s[0] = (float)rv6_fma(r->shelf_c[3], (double)t, v);
    r->shelf_s[1] = (float)rv6_fma(r->shelf_c[4], (double)t, (double)x2 * r->shelf_c[2]);
    return t;
}

#define RV6_STEP(i) r->ring[i][r->at[i] = (r->at[i] - 1) & r->mask[i]]

/* One frame, literally: used where a position wraps, and for the last frame, which leaves its butterfly values. */
static void rv6_frame(struct reverb6 *r, uint32_t n)
{
    float t, tap[8], *s = r->state, *T = r->scratch;
    RV6_STEP(RV6_MW) = rv6_filter(r, r->down[n], r->shelf);
    t = (float)((double)RV6_STEP(RV6_MQ) * (double)r->d);
    for (unsigned k = 0; k < 2; ++k) {
        float *w = &RV6_STEP(RV6_AW + k), u = (float)((double)RV6_STEP(RV6_AR + k) - r->g * (double)t);
        *w = (float)(r->g * (double)u + (double)t);
        t = u;
    }
    RV6_STEP(RV6_EW) = tap[0] = t;
    for (unsigned k = 0; k < 7; ++k) tap[k + 1] = RV6_STEP(RV6_ET + k);
    for (unsigned j = 0; j < 8; ++j) {
        float v = (float)((double)r->e * (double)RV6_STEP(RV6_MT + j));
        v = (float)((double)RV6_STEP(RV6_PR + j) * r->k[j] + (double)v);
        v = (float)((double)r->c * (double)v);
        s[j] = (float)(r->damp[j] * (double)v + r->keep[j] * (double)s[j]);
    }
    const double b = r->b;
    for (unsigned j = 0; j < 8; j += 2) {
        T[j] = (float)((double)s[j + 1] * b + (double)s[j]);
        T[j + 1] = (float)((double)s[j + 1] - b * (double)s[j]);
    }
    for (unsigned h = 0; h < 8; h += 4)
        for (unsigned j = h; j < h + 2; ++j) {
            T[8 + j] = (float)((double)T[j + 2] * b + (double)T[j]);
            T[10 + j] = (float)((double)T[j + 2] - b * (double)T[j]);
        }
    for (unsigned j = 0; j < 4; ++j) {
        T[16 + j] = (float)((double)T[12 + j] * b + (double)T[8 + j]);
        T[20 + j] = (float)((double)T[12 + j] - b * (double)T[8 + j]);
    }
    for (unsigned j = 0; j < 8; ++j) RV6_STEP(RV6_PW + j) = T[j < 7 ? 17 + j : 16];
    for (unsigned c = 0; c < r->channels; ++c) {
        if (!(r->channel_mask >> c & 1)) { r->out[r->channels * n + c] = r->in[r->channels * n + c]; continue; }
        float early = 0, late = 0;
        for (unsigned j = 0; j < 8 / r->channels; ++j) {
            unsigned m = c + j * r->channels;
            late = (float)((double)RV6_STEP(RV6_PO + m) + (double)late);
            early = (float)((double)early + (double)tap[m]);
        }
        double v = r->dry == 0 ? (double)early : (double)r->in[r->channels * n + c] * r->dry + (double)early;
        r->out[r->channels * n + c] = (float)(v + (double)late);
    }
}

typedef struct { float64x2_t lo, hi; } rv6_d4;
static inline rv6_d4 rv6_wide(float32x4_t v) { return (rv6_d4){ vcvt_f64_f32(vget_low_f32(v)), vcvt_high_f64_f32(v) }; }
static inline float32x4_t rv6_round(float64x2_t lo, float64x2_t hi) { return vcvt_high_f32_f64(vcvt_f32_f64(lo), hi); }
static inline float64x2_t rv6_store(float64x2_t v) { return vcvt_f64_f32(vcvt_f32_f64(v)); }
static inline float32x4_t rv6_reverse(float32x4_t v) { v = vrev64q_f32(v); return vextq_f32(v, v, 2); }

/* n (a multiple of 4) frames; no position wraps and no value read here is written later in the chunk. */
static void rv6_chunk(struct reverb6 *r, uint32_t first, uint32_t n)
{
    float *p[RV6_STREAMS];
    const ptrdiff_t end = -(ptrdiff_t)n;
    for (unsigned i = 0; i < RV6_STREAMS; ++i) {
        if (!rv6_stream_used(r, i)) { p[i] = NULL; continue; }
        uint32_t top = r->at[i] ? r->at[i] : r->mask[i] + 1;
        p[i] = r->ring[i] + top - 4;    /* the first four frames */
        r->at[i] = top - n;
    }
    {
        struct reverb6 f;                /* only the filter part, so that its state stays in registers */
        const float *x = r->down + first;
        float *w = p[RV6_MW] + 3;
        f.a = r->a; f.ia = r->ia; f.low[0] = r->low[0]; f.low[1] = r->low[1];
        memcpy(f.shelf_c, r->shelf_c, sizeof f.shelf_c); memcpy(f.shelf_s, r->shelf_s, sizeof f.shelf_s);
        if (r->shelf) for (uint32_t i = 0; i < n; ++i) *w-- = rv6_filter(&f, x[i], 1);
        else for (uint32_t i = 0; i < n; ++i) *w-- = rv6_filter(&f, x[i], 0);
        memcpy(r->low, f.low, sizeof f.low); memcpy(r->shelf_s, f.shelf_s, sizeof f.shelf_s);
    }
    {
        const float64x2_t g = vdupq_n_f64(r->g);
        const float gain = r->d, *q = p[RV6_MQ], *r0 = p[RV6_AR], *r1 = p[RV6_AR + 1];
        float *w0 = p[RV6_AW], *w1 = p[RV6_AW + 1], *e = p[RV6_EW];
        for (ptrdiff_t i = 0; i > end; i -= 4) {
            rv6_d4 t = rv6_wide(vmulq_n_f32(vld1q_f32(q + i), gain)), v = rv6_wide(vld1q_f32(r0 + i));
            v = rv6_wide(rv6_round(vfmsq_f64(v.lo, g, t.lo), vfmsq_f64(v.hi, g, t.hi)));
            vst1q_f32(w0 + i, rv6_round(vfmaq_f64(t.lo, g, v.lo), vfmaq_f64(t.hi, g, v.hi)));
            t = v; v = rv6_wide(vld1q_f32(r1 + i));
            float32x4_t u = rv6_round(vfmsq_f64(v.lo, g, t.lo), vfmsq_f64(v.hi, g, t.hi));
            v = rv6_wide(u);
            vst1q_f32(w1 + i, rv6_round(vfmaq_f64(t.lo, g, v.lo), vfmaq_f64(t.hi, g, v.hi)));
            vst1q_f32(e + i, u);
        }
    }
    {
        const float64x2_t b = vdupq_n_f64(r->b);
        const float64x2_t a0 = vld1q_f64(r->damp), a1 = vld1q_f64(r->damp + 2), a2 = vld1q_f64(r->damp + 4), a3 = vld1q_f64(r->damp + 6);
        const float64x2_t k0 = vld1q_f64(r->keep), k1 = vld1q_f64(r->keep + 2), k2 = vld1q_f64(r->keep + 4), k3 = vld1q_f64(r->keep + 6);
        const float32x4_t ec = { r->e, r->c, 0, 0 };
        float32x4_t f0 = vld1q_f32(r->state), f1 = vld1q_f32(r->state + 4);
        rv6_d4 s0 = rv6_wide(f0), s1 = rv6_wide(f1);
        for (ptrdiff_t i = 0; i > end; i -= 4) {
            float32x4_t v[8], row[4][2];
#pragma clang loop unroll(full)
            for (unsigned j = 0; j < 8; ++j) {
                rv6_d4 t = rv6_wide(vmulq_laneq_f32(vld1q_f32(p[RV6_MT + j] + i), ec, 0)), d = rv6_wide(vld1q_f32(p[RV6_PR + j] + i));
                const float64x2_t k = vld1q_dup_f64(&r->k[j]);
                v[j] = vmulq_laneq_f32(rv6_round(vfmaq_f64(t.lo, d.lo, k), vfmaq_f64(t.hi, d.hi, k)), ec, 1);
            }
            /* rows: one frame, paths 0-3 and 4-7 */
#pragma clang loop unroll(full)
            for (unsigned h = 0; h < 2; ++h) {
                float64x2_t x = vreinterpretq_f64_f32(vtrn1q_f32(v[4 * h], v[4 * h + 1])), y = vreinterpretq_f64_f32(vtrn2q_f32(v[4 * h], v[4 * h + 1]));
                float64x2_t z = vreinterpretq_f64_f32(vtrn1q_f32(v[4 * h + 2], v[4 * h + 3])), w = vreinterpretq_f64_f32(vtrn2q_f32(v[4 * h + 2], v[4 * h + 3]));
                row[0][h] = vreinterpretq_f32_f64(vzip1q_f64(x, z)); row[1][h] = vreinterpretq_f32_f64(vzip1q_f64(y, w));
                row[2][h] = vreinterpretq_f32_f64(vzip2q_f64(x, z)); row[3][h] = vreinterpretq_f32_f64(vzip2q_f64(y, w));
            }
#pragma clang loop unroll(full)
            for (int half = 2; half >= 0; half -= 2) {
                rv6_d4 d[2][2];          /* [later, earlier frame][paths 0-3, 4-7] */
#pragma clang loop unroll(full)
                for (int m = 1; m >= 0; --m) {
                    rv6_d4 x = rv6_wide(row[half + m][0]), y = rv6_wide(row[half + m][1]);
                    f0 = rv6_round(vfmaq_f64(vmulq_f64(a0, x.lo), k0, s0.lo), vfmaq_f64(vmulq_f64(a1, x.hi), k1, s0.hi));
                    f1 = rv6_round(vfmaq_f64(vmulq_f64(a2, y.lo), k2, s1.lo), vfmaq_f64(vmulq_f64(a3, y.hi), k3, s1.hi));
                    d[m][0] = s0 = rv6_wide(f0); d[m][1] = s1 = rv6_wide(f1);
                }
                float64x2_t x[8] = {
                    vzip1q_f64(d[0][0].lo, d[1][0].lo), vzip2q_f64(d[0][0].lo, d[1][0].lo), vzip1q_f64(d[0][0].hi, d[1][0].hi), vzip2q_f64(d[0][0].hi, d[1][0].hi),
                    vzip1q_f64(d[0][1].lo, d[1][1].lo), vzip2q_f64(d[0][1].lo, d[1][1].lo), vzip1q_f64(d[0][1].hi, d[1][1].hi), vzip2q_f64(d[0][1].hi, d[1][1].hi) };
                float64x2_t t[8];
#pragma clang loop unroll(full)
                for (unsigned j = 0; j < 8; j += 2) {
                    t[j] = rv6_store(vfmaq_f64(x[j], x[j + 1], b));
                    t[j + 1] = rv6_store(vfmsq_f64(x[j + 1], b, x[j]));
                }
#pragma clang loop unroll(full)
                for (unsigned q = 0; q < 4; ++q) {
                    const unsigned j = q + (q & 2);
                    x[q + (q & 2)] = rv6_store(vfmaq_f64(t[j], t[j + 2], b));
                    x[q + (q & 2) + 2] = rv6_store(vfmsq_f64(t[j + 2], b, t[j]));
                }
#pragma clang loop unroll(full)
                for (unsigned j = 0; j < 4; ++j) {
                    vst1_f32(p[RV6_PW + (j ? j - 1 : 7)] + i + half, vcvt_f32_f64(vfmaq_f64(x[j], x[j + 4], b)));
                    vst1_f32(p[RV6_PW + 3 + j] + i + half, vcvt_f32_f64(vfmsq_f64(x[j + 4], b, x[j])));
                }
            }
        }
        vst1q_f32(r->state, f0); vst1q_f32(r->state + 4, f1);
    }
    if (r->channels == 6) {
        for (uint32_t i = 0; i < n; ++i) for (unsigned c = 0; c < 6; ++c) {
            if (!(r->channel_mask >> c & 1)) { r->out[6 * (first + i) + c] = r->in[6 * (first + i) + c]; continue; }
            ptrdiff_t at = 3 - (ptrdiff_t)i;
            float early = p[RV6_EW + c][at] + 0.0f, late = p[RV6_PO + c][at] + 0.0f;
            double v = r->dry == 0 ? (double)early : (double)r->in[6 * (first + i) + c] * r->dry + early;
            r->out[6 * (first + i) + c] = (float)(v + late);
        }
    } else
    {
        const float *in = r->in + 2 * first;
        float *out = r->out + 2 * first;
        const float64x2_t dry = vdupq_n_f64(r->dry);
        const float32x4_t zero = vdupq_n_f32(0);
        const int wet_only = r->dry == 0;
        for (ptrdiff_t i = 0; i > end; i -= 4, in += 8, out += 8) {
            float32x4x2_t x = vld2q_f32(in);
#pragma clang loop unroll(full)
            for (unsigned c = 0; c < 2; ++c) {
                float32x4_t late = vaddq_f32(vld1q_f32(p[RV6_PO + c] + i), zero), early = vaddq_f32(vld1q_f32(p[RV6_EW + c] + i), zero);
#pragma clang loop unroll(full)
                for (unsigned m = c + 2; m < 8; m += 2) {
                    late = vaddq_f32(late, vld1q_f32(p[RV6_PO + m] + i));
                    early = vaddq_f32(early, vld1q_f32(p[RV6_EW + m] + i));
                }
                early = rv6_reverse(early); late = rv6_reverse(late);
                if (wet_only) { x.val[c] = vaddq_f32(early, late); continue; }
                rv6_d4 e = rv6_wide(early), l = rv6_wide(late), s = rv6_wide(x.val[c]);
                x.val[c] = rv6_round(vaddq_f64(vfmaq_f64(e.lo, s.lo, dry), l.lo), vaddq_f64(vfmaq_f64(e.hi, s.hi, dry), l.hi));
            }
            vst2q_f32(out, x);
        }
    }
}

/* The delay lines: first stream, distance between its streams, their number, object offsets of pointer and mask. */
static const struct { uint8_t stream, step, count; uint16_t ring, mask; } rv6_lines[12] = {
    { RV6_PR, 8, 3, 0x2D4, 0x39C }, { RV6_PR + 1, 8, 3, 0x2D8, 0x3A0 }, { RV6_PR + 2, 8, 3, 0x2DC, 0x3A4 }, { RV6_PR + 3, 8, 3, 0x2E0, 0x3A8 },
    { RV6_PR + 4, 8, 3, 0x2E4, 0x3AC }, { RV6_PR + 5, 8, 3, 0x2E8, 0x3B0 }, { RV6_PR + 6, 8, 3, 0x2EC, 0x3B4 }, { RV6_PR + 7, 8, 3, 0x2F0, 0x3B8 },
    { RV6_MW, 1, 10, 0x43C, 0x4C0 }, { RV6_EW, 1, 8, 0x510, 0x550 }, { RV6_AW, 2, 2, 0x574, 0x594 }, { RV6_AW + 1, 2, 2, 0x578, 0x598 },
};

/* Whole call: 1 if done, 0 (nothing written) if the caller must use the general code.
 * thiscall(in, out, channels, frames, rate, dry gain, channel mask); args is the guest stack at the entry. */
static int ss_fmod_reverb6_block(void *guest, uint32_t object, const void *args)
{
    unsigned char *m = guest, *o = m + object;
    const unsigned char *arg = args;
    const uint32_t in = rv6_u32(arg + 4), out = rv6_u32(arg + 8), frames = rv6_u32(arg + 16), channels = rv6_u32(arg + 12);
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    if (!(dsp_switches() >> DSP_REVERB_BLOCK & 1) || fpcr || !object || channels != 6 || !frames || frames > 1024 ||
        (channels == 2 && (rv6_u32(arg + 28) & 3) != 3) || RVU(0x2D0) != 8) return 0;
    if (channels == 6 && (!(dsp_switches() >> DSP_REVERB6 & 1) || (frames & 3))) return 0;
    double bias;
    memcpy(&bias, m + 0x100CEC18, 8);
    if ((double)(float)bias != bias) return 0;
    /* A parameter that differs from the previous block is faded in: general code. */
    static const uint16_t pair[][2] = { { 0x294, 0x2A4 }, { 0x290, 0x2B4 }, { 0x10, 0x20 }, { 0x27C, 0x28C }, { 0x2B8, 0x2C8 } };
    for (unsigned i = 0; i < sizeof pair / sizeof pair[0]; ++i) if (!(RVF(pair[i][0]) == RVF(pair[i][1]))) return 0;
    for (unsigned k = 0; k < 9; ++k) if (RVU(0x468 + 4 * k) != RVU(0x48C + 4 * k)) return 0;
    for (unsigned j = 0; j < 32; j += 4)
        if (RVU(0x314 + j) != RVU(0x334 + j) || !(RVF(0x1FC + j) == RVF(0x23C + j)) || !(RVF(0x4C + j) == RVF(0xD4 + j))) return 0;

    struct reverb6 r;
    r.channels = channels; r.channel_mask = rv6_u32(arg + 28);
    uint32_t from[18], size[18], ranges = 0;
#define RV6_RANGE(p, n) (from[ranges] = (p), size[ranges++] = (n))
    RV6_RANGE(object, 0x5AC); RV6_RANGE(in, 4 * channels * frames); RV6_RANGE(out, 4 * channels * frames); RV6_RANGE(RVU(4), 4 * frames);
    RV6_RANGE(RVU(0x1F4), 32); RV6_RANGE(RVU(0x1F8), 96);
    for (unsigned i = 0; i < 12; ++i) {
        const uint32_t ring = RVU(rv6_lines[i].ring), mask = RVU(rv6_lines[i].mask);
        if (mask > 65535 || (mask & (mask + 1))) return 0;
        RV6_RANGE(ring, 4 * (mask + 1));
        for (unsigned k = 0, s = rv6_lines[i].stream; k < rv6_lines[i].count; ++k, s += rv6_lines[i].step) {
            r.ring[s] = (float *)(m + ring); r.mask[s] = mask;
            r.at[s] = RVU(rv6_offset(s));
        }
    }
    for (unsigned i = 0; i < ranges; ++i) {
        if (!from[i] || (from[i] & 3) || (uint64_t)from[i] + size[i] > UINT64_C(0x100000000)) return 0;
        for (unsigned j = 0; j < i; ++j)
            if ((uint64_t)from[i] < (uint64_t)from[j] + size[j] && (uint64_t)from[j] < (uint64_t)from[i] + size[i] && !(i == 2 && j == 1 && in == out) &&
                !(j == 0 && (i == 4 || i == 5) && from[i] >= object + 0xF4 && from[i] + size[i] <= object + 0x1F4)) return 0;
    }
    /* Positions the original only steps and masks; the others are set below. */
    if (r.at[RV6_MW] > r.mask[RV6_MW]) return 0;
    for (unsigned i = RV6_AW; i < RV6_PR; ++i) if (r.at[i] > r.mask[i]) return 0;
    for (unsigned i = RV6_PW; i < RV6_PO; ++i) if (r.at[i] > r.mask[i]) return 0;
    r.state = (float *)(m + RVU(0x1F4)); r.scratch = (float *)(m + RVU(0x1F8)); r.down = (float *)(m + RVU(4));
    r.in = (const float *)(m + in); r.out = (float *)(m + out);
    /* NaN and infinity take the general code; here only the sign of a NaN could differ. */
    {
        static const uint16_t used[][2] = { { 0x24, 10 }, { 0x4C, 8 }, { 0x1FC, 8 }, { 0x10, 1 }, { 0x27C, 1 }, { 0x290, 2 }, { 0x2B8, 1 }, { 0x2CC, 1 } };
        const float max = 0x1.fffffep127f;
        if (!ss_fmod_finite_buffer(r.in, channels * frames, max) || !ss_fmod_finite_buffer(r.state, 8, max) || !ss_fmod_finite_buffer(arg + 24, 1, max)) return 0;
        for (unsigned i = 0; i < sizeof used / sizeof used[0]; ++i) if (!ss_fmod_finite_buffer(o + used[i][0], used[i][1], max)) return 0;
    }

    /* Entry of the original: positions from the delays, copies of the parameters, no-fade flags. */
    for (unsigned k = 0; k < 9; ++k) { r.at[RV6_MQ + k] = (RVU(0x468 + 4 * k) + r.at[RV6_MW] - 1) & r.mask[RV6_MW]; o[0x4B0 + k] = 0; }
    for (unsigned j = 0; j < 8; ++j) {
        const uint32_t w = r.at[RV6_PW + j];
        const float gain = RVF(0x1FC + 4 * j), damp = RVF(0x4C + 4 * j), keep = (float)(1.0 - (double)damp);
        r.at[RV6_PR + j] = (w + RVU(0x314 + 4 * j) - 1) & r.mask[RV6_PR + j];
        r.at[RV6_PO + j] = (w + RVU(0x354 + 4 * j) - 1) & r.mask[RV6_PO + j];
        storef(o + 0x21C + 4 * j, gain); storef(o + 0x25C + 4 * j, gain); storef(o + 0x74 + 4 * j, damp); storef(o + 0x94 + 4 * j, keep);
        o[0x394 + j] = o[0x6C + j] = 0;
        r.k[j] = gain; r.damp[j] = damp; r.keep[j] = keep;
    }
    r.e = RVF(0x294); r.d = RVF(0x290); r.a = RVF(0x10); r.b = RVF(0x27C); r.c = RVF(0x2B8); r.g = RVF(0x2CC); r.dry = loadf(arg + 24);
    storef(o + 0x29C, r.e); storef(o + 0x2AC, r.d); storef(o + 0x18, (float)r.a); storef(o + 0x284, (float)r.b); storef(o + 0x2C0, r.c);
    o[0x298] = o[0x2A8] = o[0x14] = o[0x280] = o[0x2BC] = 0;
    r.ia = (float)(1.0 - r.a);
    r.shelf = RVF(0x40) != 0;
    for (unsigned i = 0; i < 5; ++i) r.shelf_c[i] = RVF(0x2C + 4 * i);
    r.low[0] = RVF(0x24); r.low[1] = RVF(0x28); r.shelf_s[0] = RVF(0x44); r.shelf_s[1] = RVF(0x48);
    if (channels == 6) {
        const float b = (float)bias;
        for (uint32_t i = 0; i < frames; ++i) {
            float offset = i & 1 ? -b : b;
            for (unsigned c = 0; c < 6; ++c) r.out[6*i+c] = r.in[6*i+c] + offset;
            double sum = (double)r.out[6*i] + r.out[6*i+1];
            for (unsigned c = 2; c < 6; ++c) sum += r.out[6*i+c];
            r.down[i] = (float)sum;
        }
    } else
    {
        /* Alternating offset against denormals, then the mono sum of that output buffer (which starts from +0). */
        const float b = (float)bias;
        const float32x4_t vb = { b, -b, b, -b }, zero = vdupq_n_f32(0);
        uint32_t i = 0;
        for (; i + 4 <= frames; i += 4) {
            float32x4x2_t x = vld2q_f32(r.in + 2 * i);
            x.val[0] = vaddq_f32(x.val[0], vb); x.val[1] = vaddq_f32(x.val[1], vb);
            vst2q_f32(r.out + 2 * i, x);
            vst1q_f32(r.down + i, vaddq_f32(vaddq_f32(x.val[0], zero), x.val[1]));
        }
        for (; i < frames; ++i) {
            const float x = r.in[2 * i] + (i & 1 ? -b : b), y = r.in[2 * i + 1] + (i & 1 ? -b : b);
            r.out[2 * i] = x; r.out[2 * i + 1] = y;
            r.down[i] = x + 0.0f + y;
        }
    }
    /* Longest chunk in which no frame reads what another frame of the chunk has yet to write, or has overwritten. */
    uint32_t longest = 1024;
#define RV6_LIMIT(n) do { uint32_t n_ = (n); if (n_ < longest) longest = n_; } while (0)
    for (unsigned i = RV6_MQ; i < RV6_AW; ++i) RV6_LIMIT(r.mask[i] + 1 - ((r.at[i] - r.at[RV6_MW]) & r.mask[i]));
    for (unsigned i = RV6_ET; i < RV6_PR; ++i) RV6_LIMIT(r.mask[i] + 1 - ((r.at[i] - r.at[RV6_EW]) & r.mask[i]));
    for (unsigned i = 0; i < 2; ++i) RV6_LIMIT(((r.at[RV6_AR + i] - r.at[RV6_AW + i] - 1) & r.mask[RV6_AR + i]) + 1);
    for (unsigned i = 0; i < 8; ++i) {
        RV6_LIMIT(((r.at[RV6_PR + i] - r.at[RV6_PW + i] - 1) & r.mask[RV6_PR + i]) + 1);
        if (i < (8 / channels) * channels && (r.channel_mask >> (i % channels) & 1)) RV6_LIMIT(r.mask[RV6_PO + i] + 1 - ((r.at[RV6_PO + i] - r.at[RV6_PW + i]) & r.mask[RV6_PO + i]));
    }
    for (uint32_t n = 0; n < frames;) {
        uint32_t len = frames - n - 1 < longest ? frames - n - 1 : longest;
        for (unsigned i = 0; i < RV6_STREAMS; ++i) {
            if (!rv6_stream_used(&r, i)) continue;
            const uint32_t left = r.at[i] ? r.at[i] : r.mask[i] + 1;
            if (left < len) len = left;
        }
        len &= ~3u;
        if (len) rv6_chunk(&r, n, len);
        else { rv6_frame(&r, n); len = 1; }
        n += len;
    }
    for (unsigned i = 0; i < RV6_STREAMS; ++i) memcpy(o + rv6_offset(i), &r.at[i], 4);
    storef(o + 0x24, r.low[0]); storef(o + 0x28, r.low[1]); storef(o + 0x44, r.shelf_s[0]); storef(o + 0x48, r.shelf_s[1]);
    return 1;
}
#undef RVF
#undef RVU
#undef RV6_STEP
#undef RV6_RANGE
#undef RV6_LIMIT
#else
static int ss_fmod_reverb6_block(void *guest, uint32_t object, const void *args) { (void)guest; (void)object; (void)args; return 0; }
#endif

int ss_fmod_reverb_block(void *guest, uint32_t object, const void *args)
{
    uint32_t channels; memcpy(&channels, (const char *)args + 12, 4);
    if (channels == 6) return ss_fmod_reverb6_block(guest, object, args);
    return ss_fmod_reverb_stereo_block(guest, object, args);
}
