/* FMOD Ex 4.28.9 MPEG layer II/III: NEON replacements for whole lifted functions
 * (32-point DCT + synthesis window per slot, long-block IMDCT, alias reduction).
 *
 * The x87 code spills every intermediate to a 32-bit float. An x87 (53-bit) sum
 * of two floats rounded to float equals one float addition, so sums use 4-lane
 * float arithmetic. Expressions with more than one operation before the spill
 * are evaluated in 2-lane double precision, in the original order. Chains of
 * the form (float)((double)w * x + sum) are a single fused float operation; the
 * lifted code rounds them twice, which differs only when the 53-bit result is an
 * exact tie of the 24-bit one (about one operation in 2^29).
 * Included by ss_fmod_native_dsp.c; the guest ABI lives in tools/fmod_dsp_adapters.py. */
#ifdef __aarch64__

/* Tables built by the guest's 0x1007F335 at codec creation, in kernel layout. */
static struct {
    const void *window, *costab;            /* identity of the guest tables */
    float32x4_t win[4][32];                 /* win[g][c][r] = window[32*(4*g+r)+c] */
    float mid[32];                          /* window[512+c] */
    double c1[16], c2[8], c3[4], c4[2], c5;
} mpeg_tab;
static _Atomic int mpeg_tab_ready;

/* window: guest decode window; cos: the five guest cosine tables (16,8,4,2,1). */
static __attribute__((noinline, cold)) int mpeg_build_tables(const float *window, const float *const cos[5])
{
    atomic_store_explicit(&mpeg_tab_ready, 0, memory_order_relaxed);
    if (!ss_fmod_finite_buffer(window, 544, 1e10f)) return 0;
    for (unsigned g = 0; g < 4; ++g)
        for (unsigned c = 0; c < 32; ++c) {
            float lane[4];
            for (unsigned r = 0; r < 4; ++r) lane[r] = window[32 * (4 * g + r) + c];
            mpeg_tab.win[g][c] = vld1q_f32(lane);
        }
    memcpy(mpeg_tab.mid, window + 512, sizeof mpeg_tab.mid);
    for (unsigned i = 0; i < 16; ++i) mpeg_tab.c1[i] = cos[0][i];
    for (unsigned i = 0; i < 8; ++i) mpeg_tab.c2[i] = cos[1][i];
    for (unsigned i = 0; i < 4; ++i) mpeg_tab.c3[i] = cos[2][i];
    for (unsigned i = 0; i < 2; ++i) mpeg_tab.c4[i] = cos[3][i];
    mpeg_tab.c5 = cos[4][0];
    mpeg_tab.window = window;
    mpeg_tab.costab = cos[0];
    atomic_store_explicit(&mpeg_tab_ready, 1, memory_order_release);
    return 1;
}

void ss_fmod_mpeg_reset(void) { atomic_store_explicit(&mpeg_tab_ready, 0, memory_order_release); }

static inline __attribute__((always_inline)) float32x4_t mpeg_rev(float32x4_t v)
{
    v = vrev64q_f32(v);
    return vextq_f32(v, v, 2);
}

/* (float)(((double)a - b) * c) per lane; c01/c23 are the factors of lanes 0,1 and 2,3. */
static inline __attribute__((always_inline)) float32x4_t mpeg_dmul(float32x4_t a, float32x4_t b,
                                                                  float64x2_t c01, float64x2_t c23)
{
    float64x2_t lo = vmulq_f64(vsubq_f64(vcvt_f64_f32(vget_low_f32(a)), vcvt_f64_f32(vget_low_f32(b))), c01);
    float64x2_t hi = vmulq_f64(vsubq_f64(vcvt_high_f64_f32(a), vcvt_high_f64_f32(b)), c23);
    return vcvt_high_f32_f64(vcvt_f32_f64(lo), hi);
}

/* 0x10081083: dct64(out0, out1, samples); every output is stored with a stride of 16 floats. */
static inline __attribute__((always_inline)) void mpeg_dct32(float *restrict o0, float *restrict o1, const float *restrict x)
{
    const double *c1 = mpeg_tab.c1, *c2 = mpeg_tab.c2, *c3 = mpeg_tab.c3;
    float32x4_t v[8], w[8];
    /* 32 -> 2 x 16 */
    {
        float32x4_t a0 = vld1q_f32(x), a1 = vld1q_f32(x + 4), a2 = vld1q_f32(x + 8), a3 = vld1q_f32(x + 12);
        float32x4_t b0 = mpeg_rev(vld1q_f32(x + 28)), b1 = mpeg_rev(vld1q_f32(x + 24));
        float32x4_t b2 = mpeg_rev(vld1q_f32(x + 20)), b3 = mpeg_rev(vld1q_f32(x + 16));
        v[0] = vaddq_f32(a0, b0); v[1] = vaddq_f32(a1, b1);
        v[2] = vaddq_f32(a2, b2); v[3] = vaddq_f32(a3, b3);
        v[4] = mpeg_dmul(a0, b0, vld1q_f64(c1), vld1q_f64(c1 + 2));
        v[5] = mpeg_dmul(a1, b1, vld1q_f64(c1 + 4), vld1q_f64(c1 + 6));
        v[6] = mpeg_dmul(a2, b2, vld1q_f64(c1 + 8), vld1q_f64(c1 + 10));
        v[7] = mpeg_dmul(a3, b3, vld1q_f64(c1 + 12), vld1q_f64(c1 + 14));
    }
    /* 2 x 16 -> 4 x 8 */
    {
        float64x2_t k0 = vld1q_f64(c2), k1 = vld1q_f64(c2 + 2), k2 = vld1q_f64(c2 + 4), k3 = vld1q_f64(c2 + 6);
        for (unsigned h = 0; h < 8; h += 4) {
            float32x4_t b0 = mpeg_rev(v[h + 3]), b1 = mpeg_rev(v[h + 2]);
            w[h] = vaddq_f32(v[h], b0);
            w[h + 1] = vaddq_f32(v[h + 1], b1);
            w[h + 2] = mpeg_dmul(v[h], b0, k0, k1);
            w[h + 3] = mpeg_dmul(v[h + 1], b1, k2, k3);
        }
    }
    /* 4 x 8 -> 8 x 4 */
    {
        float64x2_t k0 = vld1q_f64(c3), k1 = vld1q_f64(c3 + 2);
        for (unsigned h = 0; h < 8; h += 2) {
            float32x4_t b = mpeg_rev(w[h + 1]);
            v[h] = vaddq_f32(w[h], b);
            v[h + 1] = mpeg_dmul(w[h], b, k0, k1);
        }
    }
    /* Lanes are now the blocks; the last two stages run across all of them. */
    float32x4_t P[2], Q[2], R[2], S[2], T[2];
    {
        float64x2_t k0 = vdupq_n_f64(mpeg_tab.c4[0]), k1 = vdupq_n_f64(mpeg_tab.c4[1]), k5 = vdupq_n_f64(mpeg_tab.c5);
        for (unsigned h = 0; h < 2; ++h) {
            const float32x4_t *b = v + 4 * h;
            float32x4_t t0 = vtrn1q_f32(b[0], b[1]), t1 = vtrn2q_f32(b[0], b[1]);
            float32x4_t t2 = vtrn1q_f32(b[2], b[3]), t3 = vtrn2q_f32(b[2], b[3]);
#define MPEG_Z(op, a, b) vreinterpretq_f32_f64(op(vreinterpretq_f64_f32(a), vreinterpretq_f64_f32(b)))
            float32x4_t g0 = MPEG_Z(vtrn1q_f64, t0, t2), g2 = MPEG_Z(vtrn2q_f64, t0, t2);
            float32x4_t g1 = MPEG_Z(vtrn1q_f64, t1, t3), g3 = MPEG_Z(vtrn2q_f64, t1, t3);
            float32x4_t s0 = vaddq_f32(g3, g0), s1 = vaddq_f32(g2, g1);
            float32x4_t m0 = mpeg_dmul(g0, g3, k0, k0), m1 = mpeg_dmul(g1, g2, k1, k1);
            P[h] = vaddq_f32(s0, s1);
            Q[h] = mpeg_dmul(s0, s1, k5, k5);
            R[h] = vaddq_f32(m0, m1);
            S[h] = mpeg_dmul(m0, m1, k5, k5);
            T[h] = vaddq_f32(R[h], S[h]);
        }
    }
    /* Output network: lanes 1 and 3 fold their odd half into the even one. */
    float32x4_t U0 = vaddq_f32(P[0], T[0]), V0 = vaddq_f32(Q[0], T[0]), W0 = vaddq_f32(Q[0], S[0]);
    float32x4_t U1 = vaddq_f32(P[1], T[1]), V1 = vaddq_f32(Q[1], T[1]), W1 = vaddq_f32(Q[1], S[1]);
#define MPEG_OUT(p, k, vec, lane) vst1q_lane_f32((p) + (k), (vec), (lane))
    MPEG_OUT(o0, 256, P[0], 0); MPEG_OUT(o0, 192, U0, 1); MPEG_OUT(o0, 128, T[0], 0); MPEG_OUT(o0, 64, V0, 1);
    MPEG_OUT(o0, 0, Q[0], 0); MPEG_OUT(o1, 0, Q[0], 0);
    MPEG_OUT(o1, 64, W0, 1); MPEG_OUT(o1, 128, S[0], 0); MPEG_OUT(o1, 192, S[0], 1);
    {
        /* {v118,v118,v129,v129} + {P2,T2,T2,Q2}; {v123,v123,v133} + {Q2,S2,S2}; v133 */
        float32x4_t uv = vcombine_f32(vdup_laneq_f32(U0, 3), vdup_laneq_f32(V0, 3));
        float32x4_t pt = vzip2q_f32(P[0], T[0]);            /* P2 T2 P3 T3 */
        float32x4_t tq = vzip2q_f32(T[0], Q[0]);            /* T2 Q2 T3 Q3 */
        float32x4_t a = vaddq_f32(uv, vcombine_f32(vget_low_f32(pt), vget_low_f32(tq)));
        MPEG_OUT(o0, 224, a, 0); MPEG_OUT(o0, 160, a, 1); MPEG_OUT(o0, 96, a, 2); MPEG_OUT(o0, 32, a, 3);
        float32x4_t qs = vzip2q_f32(Q[0], S[0]);            /* Q2 S2 Q3 S3 */
        float32x4_t ws = vcombine_f32(vdup_laneq_f32(W0, 3), vdup_laneq_f32(S[0], 3));
        float32x4_t b = vaddq_f32(ws, vcombine_f32(vget_low_f32(qs), vdup_laneq_f32(S[0], 2)));
        MPEG_OUT(o1, 32, b, 0); MPEG_OUT(o1, 96, b, 1); MPEG_OUT(o1, 160, b, 2); MPEG_OUT(o1, 224, S[0], 3);
    }
    {
        float32x4_t uv = vcombine_f32(vdup_laneq_f32(U1, 3), vdup_laneq_f32(V1, 3));
        float32x4_t pt = vzip2q_f32(P[1], T[1]), tq = vzip2q_f32(T[1], Q[1]);
        /* a = v166 v184 v175 v195 */
        float32x4_t a = vaddq_f32(uv, vcombine_f32(vget_low_f32(pt), vget_low_f32(tq)));
        float32x4_t qs = vzip2q_f32(Q[1], S[1]);
        float32x4_t ws = vcombine_f32(vdup_laneq_f32(W1, 3), vdup_laneq_f32(S[1], 3));
        /* b = v170 v189 v179 (v198) */
        float32x4_t b = vaddq_f32(ws, vcombine_f32(vget_low_f32(qs), vdup_laneq_f32(S[1], 2)));
        b = vsetq_lane_f32(vgetq_lane_f32(S[1], 3), b, 3);
        /* Cs = P0 v150 T0 v159 ; Cd = Q0 v154 S0 v162 */
        float32x4_t c0 = vsetq_lane_f32(vgetq_lane_f32(U1, 1), P[1], 1);
        float32x4_t c1v = vsetq_lane_f32(vgetq_lane_f32(V1, 1), T[1], 1);
        float32x4_t d0 = vsetq_lane_f32(vgetq_lane_f32(W1, 1), Q[1], 1);
        float32x4_t cs = vcombine_f32(vget_low_f32(c0), vget_low_f32(c1v));      /* P0 v150 T0 v159 */
        float32x4_t cd = vcombine_f32(vget_low_f32(d0), vget_low_f32(S[1]));     /* Q0 v154 S0 v162 */
        float32x4_t e = vaddq_f32(cs, a);                                      /* 240 176 112 48 */
        float32x4_t f = vaddq_f32(vextq_f32(cs, cd, 1), a);                    /* 208 144 80 16 */
        float32x4_t g = vaddq_f32(cd, b);                                      /* o1: 16 80 144 208 */
        float32x4_t hh = vaddq_f32(vextq_f32(cd, cd, 1), b);                   /* o1: 48 112 176 */
        MPEG_OUT(o0, 240, e, 0); MPEG_OUT(o0, 176, e, 1); MPEG_OUT(o0, 112, e, 2); MPEG_OUT(o0, 48, e, 3);
        MPEG_OUT(o0, 208, f, 0); MPEG_OUT(o0, 144, f, 1); MPEG_OUT(o0, 80, f, 2); MPEG_OUT(o0, 16, f, 3);
        MPEG_OUT(o1, 16, g, 0); MPEG_OUT(o1, 80, g, 1); MPEG_OUT(o1, 144, g, 2); MPEG_OUT(o1, 208, g, 3);
        MPEG_OUT(o1, 48, hh, 0); MPEG_OUT(o1, 112, hh, 1); MPEG_OUT(o1, 176, hh, 2); MPEG_OUT(o1, 240, S[1], 3);
    }
#undef MPEG_OUT
}

/* fistp dword (round to nearest) of 32767 * sum, then the original two compares. */
static inline __attribute__((always_inline)) int16x4_t mpeg_pcm(float32x4_t sum)
{
    float32x4_t s = vmulq_n_f32(sum, 32767.0f);
    int32x4_t q = vcvtnq_s32_f32(s);
    /* x87 integer indefinite for NaN and values >= 2^31. */
    q = vbslq_s32(vcltq_f32(s, vdupq_n_f32(2147483648.0f)), q, vdupq_n_s32(INT32_MIN));
    return vqmovn_s32(q);
}

/* 0x10081C3F: 32 PCM samples from 17 rows of 16 floats; phase is always odd here. */
static inline __attribute__((always_inline)) void mpeg_window(const float *restrict x, unsigned phase, int16_t *restrict pcm)
{
    int16x4_t back[4];
    for (unsigned g = 0; g < 4; ++g) {
        const float32x4_t *f = &mpeg_tab.win[g][16 - phase], *b = &mpeg_tab.win[g][15 + phase];
        const float *r = x + 64 * g;
        float32x4_t sf, sb;
        for (unsigned j = 0; j < 16; j += 4) {
            float32x4_t a0 = vld1q_f32(r + j), a1 = vld1q_f32(r + 16 + j), a2 = vld1q_f32(r + 32 + j), a3 = vld1q_f32(r + 48 + j);
            float32x4_t t0 = vtrn1q_f32(a0, a1), t1 = vtrn2q_f32(a0, a1), t2 = vtrn1q_f32(a2, a3), t3 = vtrn2q_f32(a2, a3);
            float32x4_t c0 = MPEG_Z(vtrn1q_f64, t0, t2), c2 = MPEG_Z(vtrn2q_f64, t0, t2);
            float32x4_t c1 = MPEG_Z(vtrn1q_f64, t1, t3), c3 = MPEG_Z(vtrn2q_f64, t1, t3);
            if (!j) {
                sf = vmulq_f32(f[0], c0);
                sb = vnegq_f32(vmulq_f32(b[0], c0));
            } else {
                sf = vfmaq_f32(sf, f[j], c0);
                sb = vfmsq_f32(sb, b[-(int)j], c0);
            }
            sf = vfmsq_f32(sf, f[j + 1], c1);
            sb = vfmsq_f32(sb, b[-(int)j - 1], c1);
            sf = vfmaq_f32(sf, f[j + 2], c2);
            sb = vfmsq_f32(sb, b[-(int)j - 2], c2);
            sf = vfmsq_f32(sf, f[j + 3], c3);
            sb = vfmsq_f32(sb, b[-(int)j - 3], c3);
        }
        vst1_s16(pcm + 4 * g, mpeg_pcm(sf));
        back[g] = vrev64_s16(mpeg_pcm(sb));             /* rows 4g+3 .. 4g */
    }
    /* Row r > 0 of the second half is sample 32 - r. */
    vst1_s16(pcm + 17, back[3]);
    vst1_s16(pcm + 21, back[2]);
    vst1_s16(pcm + 25, back[1]);
    vst1_lane_s16(pcm + 29, back[0], 0);
    vst1_lane_s16(pcm + 30, back[0], 1);
    vst1_lane_s16(pcm + 31, back[0], 2);
    const float *m = mpeg_tab.mid + 16 - phase, *r = x + 256;
    float s = m[0] * r[0];
    for (unsigned j = 2; j < 16; j += 2) s = __builtin_fmaf(m[j], r[j], s);
    vst1_lane_s16(pcm + 16, mpeg_pcm(vdupq_n_f32(s)), 0);
}

/* One slot of one channel. dct0/dct1 are the DCT outputs, NULL when the layer has none. */
int ss_fmod_mpeg_slot(const void *window, const void *const cos[5], void *dct0, void *dct1, const void *bands,
                      const void *rows, uint32_t phase, uint32_t stride, void *out)
{
    if (!atomic_load_explicit(&mpeg_tab_ready, memory_order_acquire) || mpeg_tab.window != window || mpeg_tab.costab != cos[0])
        if (!mpeg_build_tables(window, (const float *const *)cos)) return 0;
    if (bands) mpeg_dct32(dct0, dct1, bands);
    if (stride == 1) {
        mpeg_window(rows, phase, out);
    } else {
        int16_t pcm[32], *o = out;
        mpeg_window(rows, phase, pcm);
        for (unsigned i = 0; i < 32; ++i) o[(size_t)i * stride] = pcm[i];
    }
    return 1;
}
/* ---- layer III hybrid ---- */

typedef struct { float64x2_t l, h; } mpeg_d4;

static inline __attribute__((always_inline)) mpeg_d4 mpeg_wide(float32x4_t a)
{
    mpeg_d4 r = { vcvt_f64_f32(vget_low_f32(a)), vcvt_high_f64_f32(a) };
    return r;
}
static inline __attribute__((always_inline)) float32x4_t mpeg_narrow(mpeg_d4 a) { return vcvt_high_f32_f64(vcvt_f32_f64(a.l), a.h); }
static inline __attribute__((always_inline)) mpeg_d4 mpeg_da(mpeg_d4 a, mpeg_d4 b)
{ mpeg_d4 r = { vaddq_f64(a.l, b.l), vaddq_f64(a.h, b.h) }; return r; }
static inline __attribute__((always_inline)) mpeg_d4 mpeg_ds(mpeg_d4 a, mpeg_d4 b)
{ mpeg_d4 r = { vsubq_f64(a.l, b.l), vsubq_f64(a.h, b.h) }; return r; }
static inline __attribute__((always_inline)) mpeg_d4 mpeg_dk(mpeg_d4 a, double k)
{ mpeg_d4 r = { vmulq_n_f64(a.l, k), vmulq_n_f64(a.h, k) }; return r; }

#define MPEG_TRN4(a, b, c, d) do { \
    float32x4_t _t0 = vtrn1q_f32(a, b), _t1 = vtrn2q_f32(a, b), _t2 = vtrn1q_f32(c, d), _t3 = vtrn2q_f32(c, d); \
    a = MPEG_Z(vtrn1q_f64, _t0, _t2); c = MPEG_Z(vtrn2q_f64, _t0, _t2); \
    b = MPEG_Z(vtrn1q_f64, _t1, _t3); d = MPEG_Z(vtrn2q_f64, _t1, _t3); } while (0)

/* rows[18] of 4 lanes <- four arrays of 18 floats, `pitch` floats apart. */
static inline __attribute__((always_inline)) void mpeg_load18(float32x4_t *restrict v, const float *restrict p, size_t pitch)
{
    for (unsigned k = 0; k < 16; k += 4) {
        float32x4_t a = vld1q_f32(p + k), b = vld1q_f32(p + pitch + k), c = vld1q_f32(p + 2 * pitch + k), d = vld1q_f32(p + 3 * pitch + k);
        MPEG_TRN4(a, b, c, d);
        v[k] = a; v[k + 1] = b; v[k + 2] = c; v[k + 3] = d;
    }
    float32x4_t lo = vcombine_f32(vld1_f32(p + 16), vld1_f32(p + pitch + 16));
    float32x4_t hi = vcombine_f32(vld1_f32(p + 2 * pitch + 16), vld1_f32(p + 3 * pitch + 16));
    v[16] = vuzp1q_f32(lo, hi);
    v[17] = vuzp2q_f32(lo, hi);
}
static inline __attribute__((always_inline)) void mpeg_store18(float *restrict p, size_t pitch, const float32x4_t *restrict v)
{
    for (unsigned k = 0; k < 16; k += 4) {
        float32x4_t a = v[k], b = v[k + 1], c = v[k + 2], d = v[k + 3];
        MPEG_TRN4(a, b, c, d);
        vst1q_f32(p + k, a); vst1q_f32(p + pitch + k, b); vst1q_f32(p + 2 * pitch + k, c); vst1q_f32(p + 3 * pitch + k, d);
    }
    float32x4_t lo = vzip1q_f32(v[16], v[17]), hi = vzip2q_f32(v[16], v[17]);
    vst1_f32(p + 16, vget_low_f32(lo)); vst1_f32(p + pitch + 16, vget_high_f32(lo));
    vst1_f32(p + 2 * pitch + 16, vget_low_f32(hi)); vst1_f32(p + 3 * pitch + 16, vget_high_f32(hi));
}

/* 0x10085A20 on four neighbouring subbands. even/odd: the window of the even and odd
 * subbands. cst: the guest constants gathered by the adapter. The running sums stay in
 * the input like in the original: some stereo short-block granules read lines that the
 * dequantiser left from the granule before. */
static inline __attribute__((always_inline)) void mpeg_dct36x4(float *restrict in, const float *restrict prev, float *restrict next,
                                                             const float *restrict even, const float *restrict odd,
                                                             float *restrict out, const double *restrict cst)
{
    enum { A, B, C, D, E, F, G, H, TF };
    float32x4_t x[18], pv[18], nx[18];
    mpeg_load18(x, in, 18);
    for (unsigned k = 17; k; --k) x[k] = vaddq_f32(x[k], x[k - 1]);
    for (unsigned k = 17; k > 1; k -= 2) x[k] = vaddq_f32(x[k], x[k - 2]);
    mpeg_store18(in, 18, x);
#define W(v) mpeg_wide(v)
#define N(v) mpeg_narrow(v)
#define AD mpeg_da
#define SU mpeg_ds
#define K(v, i) mpeg_dk((v), cst[i])
    float32x4_t ev[9], od[9];
    {
        mpeg_d4 x4 = W(x[4]), x8 = W(x[8]), x16 = W(x[16]), x0 = W(x[0]);
        float32x4_t v49 = vmulq_n_f32(x[12], (float)cst[A]);
        mpeg_d4 d49 = W(v49);
        float32x4_t v58 = N(K(SU(AD(x16, x8), x4), A));
        float32x4_t v33 = vaddq_f32(x[0], v49);
        float32x4_t v37 = N(SU(SU(x0, d49), d49));
        float32x4_t v29 = vsubq_f32(v37, v58);
        float32x4_t v43 = N(K(AD(x8, x4), B)), v50 = N(K(SU(x8, x16), C)), v59 = N(K(AD(x16, x4), D));
        float32x4_t v12 = N(AD(AD(W(v37), W(v58)), W(v58)));
        mpeg_d4 d33 = W(v33), d43 = W(v43), d50 = W(v50), d59 = W(v59);
        float32x4_t v27 = N(SU(SU(d33, d43), d59)), v44 = N(AD(AD(d33, d50), d43)), v34 = N(AD(SU(d59, d50), d33));
        mpeg_d4 x2 = W(x[2]), x10 = W(x[10]), x14 = W(x[14]);
        float32x4_t v60 = N(K(AD(x10, x2), E)), v38 = N(K(SU(x10, x14), F)), v31 = vmulq_n_f32(x[6], (float)cst[G]);
        mpeg_d4 d60 = W(v60), d38 = W(v38), d31 = W(v31);
        float32x4_t v51 = N(AD(AD(d38, d60), d31)), v52 = N(K(AD(x14, x2), H));
        mpeg_d4 d52 = W(v52);
        float32x4_t v61 = N(AD(SU(d52, d31), d60)), v45 = N(K(SU(AD(x14, x10), x2), G)), v39 = N(SU(d38, AD(d31, d52)));
        ev[0] = vaddq_f32(v44, v51); ev[8] = vsubq_f32(v44, v51);
        ev[1] = vsubq_f32(v29, v45); ev[7] = vaddq_f32(v45, v29);
        ev[2] = vaddq_f32(v27, v39); ev[6] = vsubq_f32(v27, v39);
        ev[3] = vaddq_f32(v34, v61); ev[5] = vsubq_f32(v34, v61);
        ev[4] = v12;
    }
    {
        mpeg_d4 x1 = W(x[1]), x5 = W(x[5]), x9 = W(x[9]), x17 = W(x[17]);
        float32x4_t v53 = vmulq_n_f32(x[13], (float)cst[A]);
        mpeg_d4 d53 = W(v53);
        float32x4_t v62 = N(K(SU(AD(x9, x17), x5), A)), v35 = vaddq_f32(x[1], v53), v46 = N(SU(SU(x1, d53), d53));
        float32x4_t v28 = vsubq_f32(v46, v62);
        float32x4_t v40 = N(K(AD(x9, x5), B)), v54 = N(K(SU(x9, x17), C)), v63 = N(K(AD(x5, x17), D));
        od[4] = N(K(AD(AD(W(v46), W(v62)), W(v62)), TF + 4));
        mpeg_d4 d35 = W(v35), d40 = W(v40), d54 = W(v54), d63 = W(v63);
        float32x4_t v30 = N(SU(SU(d35, d40), d63)), v41 = N(AD(AD(d35, d54), d40)), v36 = N(AD(SU(d63, d54), d35));
        mpeg_d4 x3 = W(x[3]), x11 = W(x[11]), x15 = W(x[15]);
        float32x4_t v64 = N(K(AD(x11, x3), E)), v47 = N(K(SU(x11, x15), F)), v32 = vmulq_n_f32(x[7], (float)cst[G]);
        mpeg_d4 d64 = W(v64), d47 = W(v47), d32 = W(v32);
        float32x4_t v55 = N(AD(AD(d47, d64), d32)), v56 = N(K(AD(x15, x3), H));
        mpeg_d4 d56 = W(v56), d41 = W(v41), d55 = W(v55), d36 = W(v36), d30 = W(v30), d28 = W(v28);
        float32x4_t v65 = N(AD(SU(d56, d32), d64)), v42 = N(K(SU(AD(x15, x11), x3), G)), v48 = N(SU(d47, AD(d32, d56)));
        mpeg_d4 d65 = W(v65), d42 = W(v42), d48 = W(v48);
        od[0] = N(K(AD(d41, d55), TF)); od[8] = N(K(SU(d41, d55), TF + 8));
        od[3] = N(K(AD(d36, d65), TF + 3)); od[5] = N(K(SU(d36, d65), TF + 5));
        od[1] = N(K(SU(d28, d42), TF + 1)); od[7] = N(K(AD(d42, d28), TF + 7));
        od[2] = N(K(AD(d30, d48), TF + 2)); od[6] = N(K(SU(d30, d48), TF + 6));
    }
#undef W
#undef N
#undef AD
#undef SU
#undef K
    mpeg_load18(pv, prev, 18);
#define MPEG_WIN(k) vzip1q_f32(vld1q_dup_f32(even + (k)), vld1q_dup_f32(odd + (k)))
    for (unsigned i = 0; i < 9; ++i) {
        float32x4_t p = vaddq_f32(od[i], ev[i]), m = vsubq_f32(ev[i], od[i]);
        nx[9 + i] = vmulq_f32(MPEG_WIN(27 + i), p);
        nx[8 - i] = vmulq_f32(MPEG_WIN(26 - i), p);
        vst1q_f32(out + 32 * (8 - i), vfmaq_f32(pv[8 - i], MPEG_WIN(8 - i), m));
        vst1q_f32(out + 32 * (9 + i), vfmaq_f32(pv[9 + i], MPEG_WIN(9 + i), m));
    }
#undef MPEG_WIN
    mpeg_store18(next, 18, nx);
}

/* 0x100865A4 for a granule of long blocks: subbands below `limit` (even) run the
 * IMDCT, the rest only drain the overlap. */
int ss_fmod_mpeg_hybrid_long(void *in, const void *prev, void *next, const void *even, const void *odd,
                             void *out, uint32_t limit, const void *const cst[17])
{
    double k[17];
    for (unsigned i = 0; i < 17; ++i) k[i] = loadf(cst[i]);
    const float *p0 = prev;
    float *i0 = in, *n0 = next, *o0 = out;
    unsigned sb = 0;
    for (; sb + 4 <= limit; sb += 4)
        mpeg_dct36x4(i0 + 18 * sb, p0 + 18 * sb, n0 + 18 * sb, even, odd, o0 + sb, k);
    if (sb < limit) {                       /* one pair left */
        float ti[72] = {0}, tp[72] = {0}, tn[72], to[18 * 32];
        memcpy(ti, i0 + 18 * sb, 36 * sizeof(float));
        memcpy(tp, p0 + 18 * sb, 36 * sizeof(float));
        mpeg_dct36x4(ti, tp, tn, even, odd, to, k);
        memcpy(i0 + 18 * sb, ti, 36 * sizeof(float));
        memcpy(n0 + 18 * sb, tn, 36 * sizeof(float));
        for (unsigned s = 0; s < 18; ++s) memcpy(o0 + 32 * s + sb, to + 32 * s, 2 * sizeof(float));
        for (unsigned s = 0; s < 18; ++s) {
            o0[32 * s + sb + 2] = p0[18 * (sb + 2) + s];
            o0[32 * s + sb + 3] = p0[18 * (sb + 3) + s];
        }
        memset(n0 + 18 * (sb + 2), 0, 36 * sizeof(float));
        sb += 4;
    }
    if (sb < 32) memset(n0 + 18 * sb, 0, (32 - sb) * 18 * sizeof(float));
    for (; sb < 32; sb += 4) {
        float32x4_t v[18];
        mpeg_load18(v, p0 + 18 * sb, 18);
        for (unsigned s = 0; s < 18; ++s) vst1q_f32(o0 + 32 * s + sb, v[s]);
    }
    return 1;
}

/* 0x10085997: `count` subband boundaries, eight butterflies each; one double
 * rounding (the products are exact in double), then the float store. */
int ss_fmod_mpeg_antialias(void *samples, uint32_t count, const void *cs, const void *ca)
{
    float *d = (float *)samples + 18;
    float64x2_t s[4], a[4];
    for (unsigned i = 0; i < 4; ++i) {
        s[i] = vcvt_f64_f32(vld1_f32((const float *)cs + 2 * i));
        a[i] = vcvt_f64_f32(vld1_f32((const float *)ca + 2 * i));
    }
    for (; count; --count, d += 18)
        for (unsigned k = 0; k < 8; k += 4) {
            float32x4_t u = mpeg_rev(vld1q_f32(d - 4 - k)), v = vld1q_f32(d + k);
            float64x2_t u0 = vcvt_f64_f32(vget_low_f32(u)), u1 = vcvt_high_f64_f32(u);
            float64x2_t v0 = vcvt_f64_f32(vget_low_f32(v)), v1 = vcvt_high_f64_f32(v);
            const float64x2_t *S = s + k / 2, *A = a + k / 2;
            float64x2_t nu0 = vfmsq_f64(vmulq_f64(S[0], u0), A[0], v0), nu1 = vfmsq_f64(vmulq_f64(S[1], u1), A[1], v1);
            float64x2_t nv0 = vfmaq_f64(vmulq_f64(S[0], v0), A[0], u0), nv1 = vfmaq_f64(vmulq_f64(S[1], v1), A[1], u1);
            vst1q_f32(d - 4 - k, mpeg_rev(vcvt_high_f32_f64(vcvt_f32_f64(nu0), nu1)));
            vst1q_f32(d + k, vcvt_high_f32_f64(vcvt_f32_f64(nv0), nv1));
        }
    return 1;
}
#else
int ss_fmod_mpeg_slot(const void *window, const void *const cos[5], void *dct0, void *dct1, const void *bands,
                      const void *rows, uint32_t phase, uint32_t stride, void *out)
{
    (void)window; (void)cos; (void)dct0; (void)dct1; (void)bands; (void)rows; (void)phase; (void)stride; (void)out;
    return 0;
}
int ss_fmod_mpeg_hybrid_long(void *in, const void *prev, void *next, const void *even, const void *odd,
                             void *out, uint32_t limit, const void *const cst[17])
{
    (void)in; (void)prev; (void)next; (void)even; (void)odd; (void)out; (void)limit; (void)cst;
    return 0;
}
int ss_fmod_mpeg_antialias(void *samples, uint32_t count, const void *cs, const void *ca)
{
    (void)samples; (void)count; (void)cs; (void)ca;
    return 0;
}
#endif

/* Bit reader of 0x100808CA: byte pointer plus bit index, up to 16 bits a call. */
typedef struct { const uint8_t *p; uint32_t bit; } mpeg_bits;
static inline __attribute__((always_inline)) uint32_t mpeg_getbits(mpeg_bits *b, uint32_t n)
{
    uint32_t v = ((uint32_t)b->p[0] << 16 | (uint32_t)b->p[1] << 8 | b->p[2]) << b->bit & 0xFFFFFFu;
    if (!n) return 0;
    b->bit += n;
    b->p += b->bit >> 3;
    b->bit &= 7;
    return v >> (24 - n);
}

/* 0x100824F8: layer II dequantisation of three samples per subband and channel.
 * alloc: rows of int16 {bits, offset or group size}; muls[27][64]; groups 3, 5, 9.
 * bands: [channel * 4 + sample][32] floats. Returns the consumed bits, or -1 before any
 * write when the header fields are outside the format. */
int ss_fmod_mpeg_layer2(const void *stream, uint32_t bit, const void *alloc_table, const void *bit_alloc, const void *scales,
                        const void *muls_table, const void *const groups[3], uint32_t channels, uint32_t jsbound, uint32_t limit,
                        uint32_t part, void *bands)
{
    const int16_t *alloc = alloc_table;
    const uint32_t *ba = bit_alloc, *scale = (const uint32_t *)scales + part;
    const float *muls = muls_table;
    float *f = bands;
    if (channels - 1u >= 2u || limit > 32 || jsbound > limit || (jsbound < limit && channels != 2) || part > 2 || bit > 7) return -1;
    mpeg_bits in = { stream, bit };
    for (uint32_t sb = 0; sb < limit; ++sb) {
        /* Above the bound both channels share the samples, not the scale factors. */
        const uint32_t joint = sb >= jsbound, coded = joint ? 1 : channels;
        for (uint32_t ch = 0; ch < coded; ++ch) {
            uint32_t index = joint ? ba[1] : ba[ch];
            float *o = f + 128 * ch + sb;
            if (!index) {
                o[0] = o[32] = o[64] = 0.0f;
                if (joint) o[128] = o[160] = o[192] = 0.0f;
                continue;
            }
            const uint32_t bits = (uint16_t)alloc[2 * index], m0 = scale[0], m1 = joint ? scale[3] : 0;
            const int offset = alloc[2 * index + 1];
            if (offset < 0) {
                float a = (float)(int)(offset + (int)mpeg_getbits(&in, bits));
                float b = (float)(int)(offset + (int)mpeg_getbits(&in, bits));
                float c = (float)(int)(offset + (int)mpeg_getbits(&in, bits));
                float k = muls[64 * bits + m0];
                o[0] = a * k; o[32] = b * k; o[64] = c * k;
                if (joint) { k = muls[64 * bits + m1]; o[128] = a * k; o[160] = b * k; o[192] = c * k; }
            } else {
                const uint8_t *g = (const uint8_t *)groups[offset == 3 ? 0 : offset == 5 ? 1 : 2] + 3 * mpeg_getbits(&in, bits);
                o[0] = muls[64 * g[0] + m0]; o[32] = muls[64 * g[1] + m0]; o[64] = muls[64 * g[2] + m0];
                if (joint) { o[128] = muls[64 * g[0] + m1]; o[160] = muls[64 * g[1] + m1]; o[192] = muls[64 * g[2] + m1]; }
            }
            scale += joint ? 6 : 3;
        }
        ba += joint ? 2 : channels;
        alloc += (size_t)2 << alloc[0];
    }
    for (uint32_t ch = 0; ch < channels; ++ch)
        for (uint32_t k = 0; k < 3; ++k) memset(f + 128 * ch + 32 * k + limit, 0, (32 - limit) * sizeof(float));
    return (int)((in.p - (const uint8_t *)stream) * 8 + in.bit - bit);
}

/* Huffman trees of layer III are int16 arrays: a negative node skips forward on a set bit.
 * First level by eight bits: length 1..8 with the leaf value, or the node reached after eight. */
typedef struct { int16_t value; uint16_t length; } mpeg_code;       /* length 0: value = node offset */
static mpeg_code mpeg_codes[34][256];
static const int16_t *_Atomic mpeg_code_tree[34];

static __attribute__((noinline, cold)) void mpeg_build_codes(unsigned slot, const int16_t *tree)
{
    for (unsigned i = 0; i < 256; ++i) {
        const int16_t *n = tree;
        unsigned used = 0;
        while (*n < 0 && used < 8) {
            int skip = *n++;
            if (i >> (7 - used) & 1) n -= skip;
            ++used;
        }
        mpeg_code e = { *n < 0 ? (int16_t)(n - tree) : *n, *n < 0 ? 0 : (uint16_t)used };
        mpeg_codes[slot][i] = e;
    }
    atomic_store_explicit(&mpeg_code_tree[slot], tree, memory_order_release);
}

typedef struct { const uint8_t *p; uint32_t mask; int num, remain; } mpeg_huff;
static inline __attribute__((always_inline)) void mpeg_refill(mpeg_huff *h)
{
    while (h->num < 24) { h->mask |= (uint32_t)*h->p++ << (24 - h->num); h->num += 8; h->remain -= 8; }
}
static inline __attribute__((always_inline)) int mpeg_huffman(mpeg_huff *h, const mpeg_code *codes, const int16_t *tree)
{
    /* A tree that is a single leaf (table 0) uses no bits and reports length 0 with node 0. */
    mpeg_code e = codes[h->mask >> 24];
    if (__builtin_expect(e.length, 1)) { h->mask <<= e.length; h->num -= e.length; return e.value; }
    const int16_t *n = tree + e.value;
    if (*tree >= 0) return *tree;
    h->mask <<= 8; h->num -= 8;
    while (*n < 0) {
        int skip = *n++;
        if (h->mask >> 31) n -= skip;
        h->mask <<= 1; --h->num;
    }
    return *n;
}
static inline __attribute__((always_inline)) float mpeg_signed(mpeg_huff *h, float v)
{
    union { float f; uint32_t u; } r = { v };
    r.u ^= h->mask & 0x80000000u;
    h->mask <<= 1; --h->num;
    return r.f;
}

/* 0x10083E8E for long blocks: Huffman decoding and dequantisation of one granule.
 * tree[0..2] / linbits: the big-value tables, tree[3]: the count1 table; tree_id: their
 * numbers. gains: the granule's power table; map: {count, band} pairs; pretab, scf: one entry
 * a band. *band: highest coded band; *bits: bit position after the granule. Returns 0, or
 * 19 when the granule overruns its length, as the original does. */
int ss_fmod_mpeg_dequantize(float *restrict xr, const uint8_t *stream, uint32_t *bits, int length, const uint32_t region[3],
                            uint32_t count1, const void *const tree[4], const uint32_t tree_id[4], const uint32_t linbits[3],
                            const float *restrict gains, const float *restrict powers, const int32_t *map, const int32_t *pretab,
                            const int32_t *scf, unsigned shift, int *band)
{
    const uint8_t *base = stream;
    float *const end = xr + 576;
    mpeg_huff h = { stream + (*bits >> 3), 0, -(int)*bits & 7, 0 };
    if (h.num) { h.mask = (uint32_t)*h.p++ << (32 - h.num); }
    h.remain = length - h.num;
    int count = 0, cb = 0, top = -1;
    float gain = 0.0f;
#define MPEG_BAND() do { count = *map++; cb = *map++; \
        gain = cb == 21 ? 0.0f : gains[(uint32_t)(*pretab++ + *scf++) << shift]; } while (0)
    for (unsigned i = 0; i < 4; ++i)
        if (atomic_load_explicit(&mpeg_code_tree[tree_id[i]], memory_order_acquire) != tree[i]) mpeg_build_codes(tree_id[i], tree[i]);
    for (unsigned r = 0; r < 3; ++r) {
        const mpeg_code *codes = mpeg_codes[tree_id[r]];
        const int16_t *t = tree[r];
        const unsigned lin = linbits[r];
        for (uint32_t n = region[r]; n; --n, --count) {
            if (!count) MPEG_BAND();
            mpeg_refill(&h);
            int v = mpeg_huffman(&h, codes, t);
            for (int k = 0; k < 2; ++k) {
                unsigned q = k ? v & 15 : v >> 4;
                if (!q) { *xr++ = 0.0f; continue; }
                top = cb;
                if (q == 15 && lin) {
                    mpeg_refill(&h);
                    q += h.mask >> (32 - lin);
                    h.mask <<= lin; h.num -= lin;
                }
                *xr++ = mpeg_signed(&h, powers[q]) * gain;
            }
        }
    }
    {
        const mpeg_code *codes = mpeg_codes[tree_id[3]];
        for (; count1 && h.remain + h.num > 0; --count1) {
            mpeg_refill(&h);
            int v = mpeg_huffman(&h, codes, tree[3]);
            if (h.remain + h.num <= 0) { h.num = -h.remain; break; }
            int left = h.remain + h.num;
            for (unsigned i = 0; i < 4; ++i) {
                if (!(i & 1)) {
                    if (!count) MPEG_BAND();
                    --count;
                }
                if (v & 8 >> i) {
                    top = cb;
                    if (left <= 0) break;
                    *xr++ = mpeg_signed(&h, gain);
                    --left;
                } else *xr++ = 0.0f;
            }
        }
    }
#undef MPEG_BAND
    if (xr < end) memset(xr, 0, (size_t)((char *)end - (char *)xr));
    *band = top;
    h.remain += h.num;
    uint32_t at = (uint32_t)(h.p - base) * 8 - (uint32_t)h.num;
    *bits = h.remain > 0 ? at + (uint32_t)h.remain : at;
    return h.remain < 0 ? 19 : 0;
}

/* 0x1005B108, parametric EQ, one or two channels in full: a direct-form-I biquad whose
 * inputs, outputs and coefficients are floats and whose sum is one double accumulator.
 * Products of two floats are exact in double, so fused steps round like the x87 pair.
 * Returns 0 without touching memory when the lifted function has to run. */
int ss_fmod_param_eq(void *object, const void *input, void *output, uint32_t frames, uint32_t channels, void *bias_state)
{
    unsigned char *o = object;
    if (channels - 1u >= 2u || (*(const uint16_t *)(o + 36) & channels * 2 - 1) != channels * 2 - 1) return 0;
    /* Changed settings: the lifted function recalculates the coefficients. */
    if (!(loadf(o + 316) == loadf(o + 304) && loadf(o + 320) == loadf(o + 308) && loadf(o + 324) == loadf(o + 312))) return 0;
    uintptr_t src = (uintptr_t)input, dst = (uintptr_t)output;
    size_t bytes = (size_t)frames * channels * 4;
    if (src != dst && src < dst + bytes && dst < src + bytes) return 0;
    const double gain = (float)(1.0 / (double)loadf(o + 584)), a1 = loadf(o + 588), a2 = loadf(o + 592);
    const double b0 = loadf(o + 596), b1 = loadf(o + 600), b2 = loadf(o + 604);
    float bias = loadf(bias_state);
    const float *in = input;
    float *out = output;
#ifdef __aarch64__
    if (channels == 1) {
        double x1 = loadf(o + 328), x2 = loadf(o + 332), y1 = loadf(o + 456), y2 = loadf(o + 460);
        for (uint32_t i = 0; i < frames; ++i) {
            double x = in[i] + bias;
            double t = __builtin_fma(x2, b2, __builtin_fma(x1, b1, x * b0));
            float y = (float)(__builtin_fma(-y2, a2, __builtin_fma(-y1, a1, t)) * gain);
            out[i] = y;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            bias = -bias;
        }
        storef(o + 328, (float)x1); storef(o + 332, (float)x2); storef(o + 456, (float)y1); storef(o + 460, (float)y2);
        storef(bias_state, bias);
        return 1;
    }
    if (channels == 2) {
        float32x2x2_t xs = vld2_f32((const float *)(o + 328)), ys = vld2_f32((const float *)(o + 456));
        float64x2_t x1 = vcvt_f64_f32(xs.val[0]), x2 = vcvt_f64_f32(xs.val[1]);
        float64x2_t y1 = vcvt_f64_f32(ys.val[0]), y2 = vcvt_f64_f32(ys.val[1]);
        for (uint32_t i = 0; i < frames; ++i) {
            float64x2_t x = vcvt_f64_f32(vadd_f32(vld1_f32(in + 2 * i), vdup_n_f32(bias)));
            float64x2_t t = vfmaq_n_f64(vfmaq_n_f64(vmulq_n_f64(x, b0), x1, b1), x2, b2);
            float32x2_t y = vcvt_f32_f64(vmulq_n_f64(vfmsq_n_f64(vfmsq_n_f64(t, y1, a1), y2, a2), gain));
            vst1_f32(out + 2 * i, y);
            x2 = x1; x1 = x; y2 = y1; y1 = vcvt_f64_f32(y);
            bias = -bias;
        }
        xs.val[0] = vcvt_f32_f64(x1); xs.val[1] = vcvt_f32_f64(x2);
        ys.val[0] = vcvt_f32_f64(y1); ys.val[1] = vcvt_f32_f64(y2);
        vst2_f32((float *)(o + 328), xs); vst2_f32((float *)(o + 456), ys);
        storef(bias_state, bias);
        return 1;
    }
#endif
    double x1[2], x2[2], y1[2], y2[2];
    for (uint32_t c = 0; c < channels; ++c) {
        x1[c] = loadf(o + 328 + 8 * c); x2[c] = loadf(o + 332 + 8 * c);
        y1[c] = loadf(o + 456 + 8 * c); y2[c] = loadf(o + 460 + 8 * c);
    }
    for (uint32_t i = 0; i < frames; ++i) {
        float x[2], y[2];
        for (uint32_t c = 0; c < channels; ++c) x[c] = (float)((double)loadf(in + i * channels + c) + (double)bias);
        for (uint32_t c = 0; c < channels; ++c) {
            double t = (double)x[c] * b0 + x1[c] * b1;
            t += x2[c] * b2;
            t -= y1[c] * a1;
            t -= y2[c] * a2;
            y[c] = (float)(t * gain);
            x2[c] = x1[c]; x1[c] = x[c]; y2[c] = y1[c]; y1[c] = y[c];
        }
        for (uint32_t c = 0; c < channels; ++c) storef(out + i * channels + c, y[c]);
        bias = -bias;
    }
    for (uint32_t c = 0; c < channels; ++c) {
        storef(o + 328 + 8 * c, (float)x1[c]); storef(o + 332 + 8 * c, (float)x2[c]);
        storef(o + 456 + 8 * c, (float)y1[c]); storef(o + 460 + 8 * c, (float)y2[c]);
    }
    storef(bias_state, bias);
    return 1;
}
