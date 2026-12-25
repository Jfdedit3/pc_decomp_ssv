/* DXT1/3/5 blocks to ASTC 4x4 blocks, one for one, without decoding the texture: every GPU without S3TC
 * that the port supports (Mali since T600, PowerVR since Series 6XT) samples ASTC, at a quarter of RGBA8's
 * memory. Both formats store a line in colour space and a weight per texel, so most blocks carry over:
 *   DXT colour, one alpha       endpoints as they are, the four weights 0 21 43 64 of 64: nothing is searched
 *   DXT5 with varying alpha     two weight planes of 2 bits, endpoints of 48 levels; or one plane of 3 bits
 *                               when colour and alpha run along one line; or luminance endpoints for grey blocks
 *   DXT1 with clear texels      two planes of 3 weights
 * The candidate with the smallest error is taken. Shared by the renderer (d3d9_resource.c) and the tests.
 * Format facts: Khronos Data Format Specification, "ASTC Compressed Texture Image Formats". */
#ifndef DXT_ASTC_H
#define DXT_ASTC_H

#include <stdint.h>
#include <string.h>

enum { ASTC_Q2, ASTC_Q3, ASTC_Q4, ASTC_Q5, ASTC_Q6, ASTC_Q8, ASTC_Q10, ASTC_Q12, ASTC_Q16, ASTC_Q20, ASTC_Q24, ASTC_Q32, ASTC_Q40,
       ASTC_Q48, ASTC_Q64, ASTC_Q80, ASTC_Q96, ASTC_Q128, ASTC_Q160, ASTC_Q192, ASTC_Q256 };

typedef struct {
    uint8_t trits[3][3][3][3][3];        /* the 8 bits of five trits */
    uint8_t quints[5][5][5];             /* the 7 bits of three quints */
    uint8_t q48[256], u48[48];           /* 8-bit value to the nearest stored value, and what that decodes to */
    uint8_t q128[256], u128[128], q192[256], u192[192];
    uint16_t parts[65536];               /* texels of one part to the partition's number + 1, bit 15: they are part 1 */
} dxt_astc_tables;

typedef struct { uint64_t lo, hi; } astc_bits;

static inline void astc_put(astc_bits *b, unsigned at, unsigned value, unsigned count)
{
    uint64_t v = value & ((1u << count) - 1u);
    if (at < 64) {
        b->lo |= v << at;
        if (at + count > 64) b->hi |= v >> (64 - at);
    } else {
        b->hi |= v << (at - 64);
    }
}

/* The bounded integer sequence: `bits` low bits a value, and a trit or a quint (`base` 3, 5; 1 none). */
static inline void astc_sequence(const dxt_astc_tables *t, const uint8_t *values, unsigned n, unsigned base, unsigned bits,
    astc_bits *out, unsigned at)
{
    unsigned mask = (1u << bits) - 1u;
    if (base == 1) {
        for (unsigned i = 0; i < n; ++i, at += bits) astc_put(out, at, values[i], bits);
        return;
    }
    static const uint8_t trit_bits[5] = { 2, 2, 1, 2, 1 }, quint_bits[3] = { 3, 2, 2 };
    unsigned group = base == 3 ? 5 : 3;
    const uint8_t *part = base == 3 ? trit_bits : quint_bits;
    for (unsigned i = 0; i < n; i += group) {
        unsigned high[5] = { 0, 0, 0, 0, 0 }, packed;
        for (unsigned k = 0; k < group && i + k < n; ++k) high[k] = values[i + k] >> bits;
        packed = base == 3 ? t->trits[high[4]][high[3]][high[2]][high[1]][high[0]] : t->quints[high[2]][high[1]][high[0]];
        for (unsigned k = 0; k < group && i + k < n; ++k) {
            astc_put(out, at, values[i + k] & mask, bits);
            at += bits;
            astc_put(out, at, packed, part[k]);
            at += part[k];
            packed >>= part[k];
        }
    }
}

/* ------------------------------------------------------------- tables */

/* What a stored endpoint value of `bits` bits and a trit decodes to (the specification's formula). */
static inline unsigned astc_unquant_trit(unsigned value, unsigned bits)
{
    unsigned a = value & 1 ? 0x1FF : 0, d = value >> bits, m = (value & ((1u << bits) - 1u)) >> 1, b, c;
    switch (bits) {
    case 1: b = 0; c = 204; break;
    case 2: b = m ? 0x116 : 0; c = 93; break;                                   /* b000b0bb0 */
    case 3: b = (m & 3) << 7 | (m & 3) << 2 | (m & 3); c = 44; break;           /* cb000cbcb */
    case 4: b = (m & 7) << 6 | (m & 7); c = 22; break;                          /* dcb000dcb */
    case 5: b = (m & 15) << 5 | (m & 15) >> 2; c = 11; break;                   /* edcb000ed */
    default: b = (m & 31) << 4 | (m & 31) >> 4; c = 5; break;                   /* fedcb000f */
    }
    unsigned v = d * c + b;
    v ^= a;
    return (a & 0x80) | (v >> 2);
}

static inline void astc_nearest(const uint8_t *decoded, unsigned count, uint8_t *nearest)
{
    for (int v = 0; v < 256; ++v) {
        int best = 1 << 30;
        for (unsigned i = 0; i < count; ++i) {
            int d = decoded[i] - v;
            if (d * d < best) { best = d * d; nearest[v] = (uint8_t)i; }
        }
    }
}

/* The specification's partition function for a block of 4x4 texels in two parts: the texels of part 1. */
static inline unsigned astc_partition(unsigned number)
{
    unsigned seed = number + 1024, p = seed, mask = 0;
    p ^= p >> 15; p -= p << 17; p += p << 7; p += p << 4; p ^= p >> 5;
    p += p << 16; p ^= p >> 7; p ^= p >> 3; p ^= p << 6; p ^= p >> 17;
    unsigned s[4], first = seed & 1 ? (seed & 2 ? 4 : 5) : 5, second = seed & 1 ? 5 : (seed & 2 ? 4 : 5);
    for (unsigned i = 0; i < 4; ++i) { unsigned n = p >> (4 * i) & 15; s[i] = n * n >> (i & 1 ? second : first); }
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned x = 0; x < 4; ++x) {
            unsigned a = (s[0] * 2 * x + s[1] * 2 * y + (p >> 14)) & 63, b = (s[2] * 2 * x + s[3] * 2 * y + (p >> 10)) & 63;
            if (a < b) mask |= 1u << (4 * y + x);
        }
    return mask;
}

static inline void dxt_astc_init(dxt_astc_tables *t)
{
    memset(t->parts, 0, sizeof t->parts);
    for (unsigned i = 0; i < 1024; ++i) {
        unsigned mask = astc_partition(i);
        if (!mask || mask == 0xFFFF) continue;
        t->parts[mask] = (uint16_t)((i + 1) | 0x8000);
        t->parts[mask ^ 0xFFFF] = (uint16_t)(i + 1);
    }
    /* The inverse of the specification's decoding of five trits in 8 bits and three quints in 7 bits. */
    for (int T = 255; T >= 0; --T) {
        unsigned c, d0, d1, d2, d3, d4, b = (unsigned)T;
        if ((b >> 2 & 7) == 7) { c = (b >> 5 & 7) << 2 | (b & 3); d4 = d3 = 2; }
        else { c = b & 31; if ((b >> 5 & 3) == 3) { d4 = 2; d3 = b >> 7 & 1; } else { d4 = b >> 7 & 1; d3 = b >> 5 & 3; } }
        if ((c & 3) == 3) { d2 = 2; d1 = c >> 4 & 1; d0 = (c >> 3 & 1) << 1 | ((c >> 2 & 1) & ~(c >> 3 & 1) & 1); }
        else if ((c >> 2 & 3) == 3) { d2 = 2; d1 = 2; d0 = c & 3; }
        else { d2 = c >> 4 & 1; d1 = c >> 2 & 3; d0 = (c >> 1 & 1) << 1 | ((c & 1) & ~(c >> 1 & 1) & 1); }
        t->trits[d4][d3][d2][d1][d0] = (uint8_t)T;
    }
    for (int Q = 127; Q >= 0; --Q) {
        unsigned q = (unsigned)Q, c, d0, d1, d2;
        if ((q >> 1 & 3) == 3 && (q >> 5 & 3) == 0) {
            d2 = (q & 1) << 2 | ((q >> 4 & 1) & ~(q & 1) & 1) << 1 | ((q >> 3 & 1) & ~(q & 1) & 1);
            d1 = d0 = 4;
        } else {
            if ((q >> 1 & 3) == 3) { d2 = 4; c = (q >> 3 & 3) << 3 | (~(q >> 5) & 3) << 1 | (q & 1); }
            else { d2 = q >> 5 & 3; c = q & 31; }
            if ((c & 7) == 5) { d1 = 4; d0 = c >> 3 & 3; } else { d1 = c >> 3 & 3; d0 = c & 7; }
        }
        if (d0 < 5 && d1 < 5 && d2 < 5) t->quints[d2][d1][d0] = (uint8_t)Q;
    }
    for (unsigned i = 0; i < 48; ++i) t->u48[i] = (uint8_t)astc_unquant_trit(i, 4);
    for (unsigned i = 0; i < 192; ++i) t->u192[i] = (uint8_t)astc_unquant_trit(i, 6);
    for (unsigned i = 0; i < 128; ++i) t->u128[i] = (uint8_t)(i << 1 | i >> 6);
    astc_nearest(t->u48, 48, t->q48);
    astc_nearest(t->u128, 128, t->q128);
    astc_nearest(t->u192, 192, t->q192);
}

/* -------------------------------------------------------------- blocks */

typedef struct { uint8_t r, g, b, a; } dxt_texel;

static inline int astc_mix(int a, int b, int w)
{
    /* the decoder's interpolation at 16 bits, its upper 8 bits */
    return ((a * 257 * (64 - w) + b * 257 * w + 32) >> 6) >> 8;
}

/* Block mode: a 4x4 weight grid of the quantization `q`, one or two weight planes. */
static inline unsigned astc_mode(unsigned q, int dual)
{
    unsigned r = (q < ASTC_Q10 ? q : q - ASTC_Q10) + 2;
    return (r >> 1) | (r & 1) << 4 | 2u << 5 | (q >= ASTC_Q10 ? 1u << 9 : 0) | (dual ? 1u << 10 : 0);
}

static inline void astc_finish(uint8_t *out, astc_bits block, astc_bits weights)
{
    /* the weights run down from the top bit */
    uint64_t lo = block.lo | __builtin_bitreverse64(weights.hi), hi = block.hi | __builtin_bitreverse64(weights.lo);
    memcpy(out, &lo, 8);
    memcpy(out + 8, &hi, 8);
}

/* RGBA endpoints at 8 bits and one plane of the weights 0..3 (quantization 4) or 0..2 (quantization 3). */
static inline void astc_block_line(const dxt_astc_tables *t, const uint8_t e0[4], const uint8_t e1[4], const uint8_t w[16],
    unsigned q, uint8_t *out)
{
    astc_bits block = { 0, 0 }, weights = { 0, 0 };
    uint8_t idx[16];
    unsigned top = q == ASTC_Q4 ? 3 : 2;
    const uint8_t *a = e0, *b = e1;
    int swap = e1[0] + e1[1] + e1[2] < e0[0] + e0[1] + e0[2];
    if (swap) { a = e1; b = e0; }
    for (int i = 0; i < 16; ++i) idx[i] = (uint8_t)(swap ? top - w[i] : w[i]);
    astc_put(&block, 0, astc_mode(q, 0), 11);
    astc_put(&block, 13, 12, 4);                      /* RGBA, direct */
    for (unsigned c = 0; c < 4; ++c) { astc_put(&block, 17 + 16 * c, a[c], 8); astc_put(&block, 25 + 16 * c, b[c], 8); }
    if (q == ASTC_Q4) astc_sequence(t, idx, 16, 1, 2, &weights, 0);
    else astc_sequence(t, idx, 16, 3, 0, &weights, 0);
    astc_finish(out, block, weights);
}

static inline void dxt_565(unsigned c, uint8_t *out)
{
    unsigned r = c >> 11, g = c >> 5 & 63, b = c & 31;
    out[0] = (uint8_t)(r << 3 | r >> 2);
    out[1] = (uint8_t)(g << 2 | g >> 4);
    out[2] = (uint8_t)(b << 3 | b >> 2);
}

/* DXT's four colours in the order of a line's weights: index 0, 2, 3, 1. */
static const uint8_t dxt_order4[4] = { 0, 3, 1, 2 }, dxt_order3[4] = { 0, 2, 1, 0 };

typedef struct {
    const dxt_astc_tables *t;
    uint8_t c0[4], c1[4];                /* the DXT colour endpoints */
    uint8_t w[16];                       /* weights 0..3 between them */
    uint8_t alpha[16];
    uint8_t amin, amax;
} dxt_block;

/* The best two endpoints of a plane whose texels take the nearest of `levels` evenly spaced weights: starts at the
   extremes and moves them once to the least-squares fit of the weights this gives. */
static inline unsigned astc_fit(const uint8_t v[16], const uint8_t *steps, unsigned levels, const uint8_t *quant,
    const uint8_t *unquant, unsigned lo, unsigned hi, uint8_t w[16], uint8_t ends[2])
{
    unsigned best = ~0u;
    int a = (int)lo, b = (int)hi;
    for (int pass = 0; pass < 2; ++pass) {
        uint8_t qa = quant ? quant[a] : (uint8_t)a, qb = quant ? quant[b] : (uint8_t)b, idx[16];
        int ua = unquant ? unquant[qa] : qa, ub = unquant ? unquant[qb] : qb, value[8];
        unsigned error = 0;
        for (unsigned k = 0; k < levels; ++k) value[k] = astc_mix(ua, ub, steps[k]);
        for (int i = 0; i < 16; ++i) {
            int d = 256;
            for (unsigned k = 0; k < levels; ++k) {
                int e = value[k] > v[i] ? value[k] - v[i] : v[i] - value[k];
                if (e < d) { d = e; idx[i] = (uint8_t)k; }
            }
            error += (unsigned)(d * d);
        }
        if (error < best) { best = error; memcpy(w, idx, 16); ends[0] = qa; ends[1] = qb; }
        if (pass || !best) break;
        /* least squares: v = a (1 - w) + b w */
        int aa = 0, ab = 0, bb = 0, av = 0, bv = 0;
        for (int i = 0; i < 16; ++i) {
            int y = steps[idx[i]], x = 64 - y;
            aa += x * x; ab += x * y; bb += y * y; av += x * v[i]; bv += y * v[i];
        }
        long long det = (long long)aa * bb - (long long)ab * ab;
        if (det <= 0) break;
        long long na = 64 * ((long long)av * bb - (long long)bv * ab), nb = 64 * ((long long)bv * aa - (long long)av * ab);
        na = (na + (na >= 0 ? det / 2 : -det / 2)) / det;
        nb = (nb + (nb >= 0 ? det / 2 : -det / 2)) / det;
        a = na < 0 ? 0 : na > 255 ? 255 : (int)na;
        b = nb < 0 ? 0 : nb > 255 ? 255 : (int)nb;
    }
    return best;
}

static const uint8_t astc_steps4[4] = { 0, 21, 43, 64 }, astc_steps5[5] = { 0, 16, 32, 48, 64 },
                     astc_steps8[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };

static inline unsigned dxt_color_error(const dxt_block *s, const uint8_t decoded[4][3], const uint8_t w[16])
{
    static const uint8_t to64[4] = { 0, 1, 2, 3 };
    unsigned error = 0;
    int ref[4][3];
    for (int c = 0; c < 3; ++c) {
        ref[0][c] = s->c0[c];
        ref[1][c] = (2 * s->c0[c] + s->c1[c] + 1) / 3;
        ref[2][c] = (s->c0[c] + 2 * s->c1[c] + 1) / 3;
        ref[3][c] = s->c1[c];
    }
    unsigned pair[4][4];
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) {
            pair[i][k] = 0;
            for (int c = 0; c < 3; ++c) { int d = ref[i][c] - decoded[k][c]; pair[i][k] += (unsigned)(d * d); }
        }
    for (int i = 0; i < 16; ++i) error += pair[s->w[i]][to64[w[i]]];
    return error;
}

/* Colour and alpha in a plane each: weights of 4 levels, endpoints of 48. */
static inline unsigned astc_dual_rgba(const dxt_block *s, uint8_t *out)
{
    const dxt_astc_tables *t = s->t;
    uint8_t aw[16], ae[2], v[8], both[32], decoded[4][3];
    unsigned error = astc_fit(s->alpha, astc_steps4, 4, t->q48, t->u48, s->amin, s->amax, aw, ae);
    int sum = 0;
    for (int c = 0; c < 3; ++c) {
        v[2 * c] = t->q48[s->c0[c]];
        v[2 * c + 1] = t->q48[s->c1[c]];
        int a = t->u48[v[2 * c]], b = t->u48[v[2 * c + 1]];
        sum += b - a;
        for (int k = 0; k < 4; ++k) decoded[k][c] = (uint8_t)astc_mix(a, b, astc_steps4[k]);
    }
    error += dxt_color_error(s, decoded, s->w);
    v[6] = ae[0];
    v[7] = ae[1];
    if (sum < 0) for (int c = 0; c < 4; ++c) { uint8_t x = v[2 * c]; v[2 * c] = v[2 * c + 1]; v[2 * c + 1] = x; }
    for (int i = 0; i < 16; ++i) {
        both[2 * i] = (uint8_t)(sum < 0 ? 3 - s->w[i] : s->w[i]);
        both[2 * i + 1] = (uint8_t)(sum < 0 ? 3 - aw[i] : aw[i]);
    }
    astc_bits block = { 0, 0 }, weights = { 0, 0 };
    astc_put(&block, 0, astc_mode(ASTC_Q4, 1), 11);
    astc_put(&block, 13, 12, 4);
    astc_sequence(t, v, 8, 3, 4, &block, 17);
    astc_put(&block, 128 - 64 - 2, 3, 2);             /* the second plane is alpha's */
    astc_sequence(t, both, 32, 1, 2, &weights, 0);
    astc_finish(out, block, weights);
    return error;
}

/* Luminance and alpha in a plane each: 4 levels exactly as DXT's, or 5 for a finer alpha; endpoints at 8 bits. */
static inline unsigned astc_dual_la(const dxt_block *s, unsigned levels, uint8_t *out)
{
    const dxt_astc_tables *t = s->t;
    uint8_t aw[16], ae[2], lw[16], le[2], both[32], luma[16];
    int l0 = (s->c0[0] + s->c0[1] + s->c0[2] + 1) / 3, l1 = (s->c1[0] + s->c1[1] + s->c1[2] + 1) / 3;
    const uint8_t *steps = levels == 4 ? astc_steps4 : astc_steps5;
    int line[4] = { l0, (2 * l0 + l1 + 1) / 3, (l0 + 2 * l1 + 1) / 3, l1 };
    for (int i = 0; i < 16; ++i) luma[i] = (uint8_t)line[s->w[i]];
    unsigned error = astc_fit(s->alpha, steps, levels, NULL, NULL, s->amin, s->amax, aw, ae);
    astc_fit(luma, steps, levels, NULL, NULL, (unsigned)(l0 < l1 ? l0 : l1), (unsigned)(l0 < l1 ? l1 : l0), lw, le);
    for (int i = 0; i < 16; ++i) {
        int l = astc_mix(le[0], le[1], steps[lw[i]]);
        for (int c = 0; c < 3; ++c) {
            static const uint8_t part[4] = { 0, 1, 2, 3 };
            int k = part[s->w[i]], r = ((3 - k) * s->c0[c] + k * s->c1[c] + 1) / 3, d = r - l;
            error += (unsigned)(d * d);
        }
    }
    uint8_t v[4] = { le[0], le[1], ae[0], ae[1] };
    for (int i = 0; i < 16; ++i) { both[2 * i] = lw[i]; both[2 * i + 1] = aw[i]; }
    astc_bits block = { 0, 0 }, weights = { 0, 0 };
    astc_put(&block, 0, astc_mode(levels == 4 ? ASTC_Q4 : ASTC_Q5, 1), 11);
    astc_put(&block, 13, 4, 4);                       /* luminance and alpha, direct */
    astc_sequence(t, v, 4, 1, 8, &block, 17);
    astc_put(&block, 128 - (levels == 4 ? 64 : 75) - 2, 3, 2);
    if (levels == 4) astc_sequence(t, both, 32, 1, 2, &weights, 0);
    else astc_sequence(t, both, 32, 5, 0, &weights, 0);
    astc_finish(out, block, weights);
    return error;
}

/* One line through colour and alpha with 8 weights, taken from alpha; colour's endpoints by least squares. */
static inline unsigned astc_single_rgba(const dxt_block *s, uint8_t *out)
{
    const dxt_astc_tables *t = s->t;
    uint8_t w[16], ae[2], v[8];
    unsigned error = astc_fit(s->alpha, astc_steps8, 8, t->q192, t->u192, s->amin, s->amax, w, ae);
    int aa = 0, ab = 0, bb = 0, sum = 0;
    for (int i = 0; i < 16; ++i) { int y = astc_steps8[w[i]], x = 64 - y; aa += x * x; ab += x * y; bb += y * y; }
    long long det = (long long)aa * bb - (long long)ab * ab;
    for (int c = 0; c < 3; ++c) {
        int part[4] = { s->c0[c], (2 * s->c0[c] + s->c1[c] + 1) / 3, (s->c0[c] + 2 * s->c1[c] + 1) / 3, s->c1[c] };
        int av = 0, bv = 0;
        for (int i = 0; i < 16; ++i) { int y = astc_steps8[w[i]], x = 64 - y; av += x * part[s->w[i]]; bv += y * part[s->w[i]]; }
        long long a, b;
        if (det > 0) {
            a = 64 * ((long long)av * bb - (long long)bv * ab) / det;
            b = 64 * ((long long)bv * aa - (long long)av * ab) / det;
        } else {
            a = b = (av + bv) / (64 * 16);
        }
        v[2 * c] = t->q192[a < 0 ? 0 : a > 255 ? 255 : a];
        v[2 * c + 1] = t->q192[b < 0 ? 0 : b > 255 ? 255 : b];
        int ua = t->u192[v[2 * c]], ub = t->u192[v[2 * c + 1]];
        sum += ub - ua;
        for (int i = 0; i < 16; ++i) { int d = astc_mix(ua, ub, astc_steps8[w[i]]) - part[s->w[i]]; error += (unsigned)(d * d); }
    }
    v[6] = ae[0];
    v[7] = ae[1];
    if (sum < 0) {
        for (int c = 0; c < 4; ++c) { uint8_t x = v[2 * c]; v[2 * c] = v[2 * c + 1]; v[2 * c + 1] = x; }
        for (int i = 0; i < 16; ++i) w[i] = (uint8_t)(7 - w[i]);
    }
    astc_bits block = { 0, 0 }, weights = { 0, 0 };
    astc_put(&block, 0, astc_mode(ASTC_Q8, 0), 11);
    astc_put(&block, 13, 12, 4);
    astc_sequence(t, v, 8, 3, 6, &block, 17);
    astc_sequence(t, w, 16, 1, 3, &weights, 0);
    astc_finish(out, block, weights);
    return error;
}

/* DXT1's three colours with clear black texels. The best case: the clear texels are one of the format's 1024
   ways to part a block in two, and get a part of their own; three weights, endpoints of 128 levels. */
static inline int astc_parted(const dxt_block *s, const uint8_t index[16], unsigned mask, uint8_t *out)
{
    const dxt_astc_tables *t = s->t;
    unsigned seed = t->parts[mask];
    if (!seed) return 0;
    unsigned clear = seed >> 15;                      /* the part the clear texels are in */
    uint8_t v[10], w[16], *color = v + (clear ? 0 : 4);
    memset(v, 0, sizeof v);
    int sum = 0;
    for (int c = 0; c < 3; ++c) {
        color[2 * c] = t->q128[s->c0[c]];
        color[2 * c + 1] = t->q128[s->c1[c]];
        sum += t->u128[color[2 * c + 1]] - t->u128[color[2 * c]];
    }
    if (sum < 0) for (int c = 0; c < 3; ++c) { uint8_t x = color[2 * c]; color[2 * c] = color[2 * c + 1]; color[2 * c + 1] = x; }
    for (int i = 0; i < 16; ++i) {
        unsigned k = index[i] == 3 ? 0 : dxt_order3[index[i]];
        w[i] = (uint8_t)(sum < 0 ? 2 - k : k);
    }
    astc_bits block = { 0, 0 }, weights = { 0, 0 };
    astc_put(&block, 0, astc_mode(ASTC_Q3, 0) | 1u << 11, 13);
    astc_put(&block, 13, (seed & 0x7FFF) - 1, 10);
    /* the clear part has luminance and alpha (4), the other RGB (8): class 1 and one class up */
    astc_put(&block, 23, 2 | (clear ? 1u : 2u) << 2, 6);
    astc_sequence(t, v, 10, 1, 7, &block, 29);
    astc_sequence(t, w, 16, 3, 0, &weights, 0);
    astc_finish(out, block, weights);
    return 1;
}

/* Otherwise colour and alpha in a plane each, 4 weights, 48 levels: the colour line runs between the two of
   { colour 0, colour 1, black } that fit the texels best. Black counts: clear texels blend into their neighbours. */
static inline void astc_clear_texels(const dxt_block *s, const uint8_t index[16], uint8_t *out)
{
    const dxt_astc_tables *t = s->t;
    static const uint8_t black[4] = { 0, 0, 0, 0 };
    unsigned mask = 0, count[4] = { 0, 0, 0, 0 }, best = ~0u;
    for (int i = 0; i < 16; ++i) { mask |= (unsigned)(index[i] == 3) << i; count[index[i]]++; }
    if (astc_parted(s, index, mask, out)) return;
    uint8_t v[8], both[32], choice[4] = { 0, 0, 0, 0 };
    const uint8_t *ends[3][2] = { { black, s->c0 }, { black, s->c1 }, { s->c0, s->c1 } };
    for (int k = 0; k < 3; ++k) {
        uint8_t q[6], pick[4];
        int line[4][3], sum = 0;
        unsigned error = 0;
        for (int c = 0; c < 3; ++c) {
            q[2 * c] = t->q48[ends[k][0][c]];
            q[2 * c + 1] = t->q48[ends[k][1][c]];
            sum += t->u48[q[2 * c + 1]] - t->u48[q[2 * c]];
        }
        if (sum < 0) for (int c = 0; c < 3; ++c) { uint8_t x = q[2 * c]; q[2 * c] = q[2 * c + 1]; q[2 * c + 1] = x; }
        for (int w = 0; w < 4; ++w)
            for (int c = 0; c < 3; ++c) line[w][c] = astc_mix(t->u48[q[2 * c]], t->u48[q[2 * c + 1]], astc_steps4[w]);
        for (int j = 0; j < 4; ++j) {
            unsigned nearest = ~0u;
            for (int w = 0; w < 4; ++w) {
                unsigned d = 0;
                for (int c = 0; c < 3; ++c) {
                    int want = j == 0 ? s->c0[c] : j == 1 ? s->c1[c] : j == 2 ? (s->c0[c] + s->c1[c]) / 2 : 0;
                    d += (unsigned)((want - line[w][c]) * (want - line[w][c]));
                }
                if (d < nearest) { nearest = d; pick[j] = (uint8_t)w; }
            }
            error += nearest * count[j];
        }
        if (error < best) { best = error; memcpy(v, q, 6); memcpy(choice, pick, 4); }
    }
    v[6] = 0;
    v[7] = t->q48[255];
    for (int i = 0; i < 16; ++i) { both[2 * i] = choice[index[i]]; both[2 * i + 1] = index[i] == 3 ? 0 : 3; }
    astc_bits block = { 0, 0 }, weights = { 0, 0 };
    astc_put(&block, 0, astc_mode(ASTC_Q4, 1), 11);
    astc_put(&block, 13, 12, 4);
    astc_sequence(t, v, 8, 3, 4, &block, 17);
    astc_put(&block, 128 - 64 - 2, 3, 2);
    astc_sequence(t, both, 32, 1, 2, &weights, 0);
    astc_finish(out, block, weights);
}

static inline uint64_t astc_spread2(uint32_t v)            /* pairs of bits to the low half of each four */
{
    uint64_t x = v;
    x = (x | x << 16) & 0x0000FFFF0000FFFFull;
    x = (x | x << 8) & 0x00FF00FF00FF00FFull;
    x = (x | x << 4) & 0x0F0F0F0F0F0F0F0Full;
    return (x | x << 2) & 0x3333333333333333ull;
}

/* The two-plane block straight from DXT5's indices. Its alphas lie on evenly spaced steps between two values, so the
   best ends and weights for a run of n used steps are known in advance. */
static inline void astc_dual_direct(const dxt_block *s, const uint8_t *in, uint32_t color_bits, uint64_t index, uint8_t *out)
{
    const dxt_astc_tables *t = s->t;
    /* by the number of steps used: ends in eighths of a step from the first used one, weights as pairs of bits */
    static const struct { uint8_t from, to; uint16_t weights; } fit[9] = {
        { 0, 0, 0 }, { 0, 0, 0 }, { 0, 8, 0x000C }, { 0, 24, 0x0024 }, { 0, 24, 0x00E4 },
        { 1, 33, 0x0394 }, { 4, 40, 0x0E90 }, { 5, 50, 0x3A50 }, { 4, 52, 0xFA50 } };
    static const uint8_t place8[8] = { 0, 7, 1, 2, 3, 4, 5, 6 }, place6[8] = { 0, 5, 1, 2, 3, 4, 0, 0 };
    int a0 = in[0], a1 = in[1], steps = a0 > a1 ? 7 : 5;
    const uint8_t *place = a0 > a1 ? place8 : place6;
    unsigned used = 0;
    for (int i = 0; i < 48; i += 3) used |= 1u << (index >> i & 7);
    unsigned first = 8, last = 0, map = 0;            /* map: index to weight */
    int e0 = 255, e1 = 0;
    if (steps == 5 && used > 63) {                    /* the values 0 and 255 beside the line: from the least to the most */
        int value[8];
        for (int k = 0; k < 8; ++k) {
            value[k] = k == 6 ? 0 : k == 7 ? 255 : (a0 * (5 - place[k]) + a1 * place[k] + 2) / 5;
            if (!(used >> k & 1)) continue;
            if (value[k] < e0) e0 = value[k];
            if (value[k] > e1) e1 = value[k];
        }
        for (int k = 0; k < 8; ++k) {
            int d = 6 * (value[k] - e0), range = e1 - e0;
            if (used >> k & 1) map |= (unsigned)((d >= range) + (d >= 3 * range) + (d >= 5 * range)) << (2 * k);
        }
    } else {
    for (unsigned k = 0; k < 8; ++k)
        if (used >> k & 1) { if (place[k] < first) first = place[k]; if (place[k] > last) last = place[k]; }
    unsigned n = last - first + 1;
    int from = (int)first * 8 + fit[n].from, to = (int)first * 8 + fit[n].to, down = 0;
    if (n == 3 && to > steps * 8) { from -= 8; to -= 8; down = 1; }
    for (unsigned k = 0; k < 8; ++k)
        if (used >> k & 1) map |= ((fit[n].weights >> (2 * (place[k] - first)) & 3) + (unsigned)down) << (2 * k);
    int span = steps * 8;
    e0 = (a0 * (span - from) + a1 * from + span / 2) / span;
    e1 = (a0 * (span - to) + a1 * to + span / 2) / span;
    }
    uint32_t aw = 0;
    for (int i = 0; i < 16; ++i) aw |= (map >> (2 * (index >> (3 * i) & 7)) & 3) << (2 * i);
    uint8_t v[8];
    int sum = 0;
    for (int c = 0; c < 3; ++c) {
        v[2 * c] = t->q48[s->c0[c]];
        v[2 * c + 1] = t->q48[s->c1[c]];
        sum += t->u48[v[2 * c + 1]] - t->u48[v[2 * c]];
    }
    v[6] = t->q48[e0];
    v[7] = t->q48[e1];
    /* DXT's colour indices 0 1 2 3 are the weights 0 3 1 2 */
    uint32_t cw = (color_bits & 0x55555555u) << 1 | ((color_bits ^ color_bits >> 1) & 0x55555555u);
    if (sum < 0) {
        for (int c = 0; c < 4; ++c) { uint8_t x = v[2 * c]; v[2 * c] = v[2 * c + 1]; v[2 * c + 1] = x; }
        cw = ~cw;
        aw = ~aw;
    }
    astc_bits block = { 0, 0 }, weights = { astc_spread2(cw) | astc_spread2(aw) << 2, 0 };
    astc_put(&block, 0, astc_mode(ASTC_Q4, 1), 11);
    astc_put(&block, 13, 12, 4);
    astc_sequence(t, v, 8, 3, 4, &block, 17);
    astc_put(&block, 128 - 64 - 2, 3, 2);
    astc_finish(out, block, weights);
}

/* One block: `kind` 1, 3 or 5 for DXT1, DXT2/3, DXT4/5; `search` compares the candidates for a DXT5 block with
   varying alpha, about ten times the work for 0.7 dB less error in alpha. */
static inline void dxt_astc_block(const dxt_astc_tables *t, int kind, int search, const uint8_t *in, uint8_t *out)
{
    const uint8_t *color = kind == 1 ? in : in + 8;
    unsigned c0 = color[0] | (unsigned)color[1] << 8, c1 = color[2] | (unsigned)color[3] << 8;
    uint32_t bits = color[4] | (uint32_t)color[5] << 8 | (uint32_t)color[6] << 16 | (uint32_t)color[7] << 24;
    dxt_block s;
    s.t = t;
    dxt_565(c0, s.c0);
    dxt_565(c1, s.c1);
    s.c0[3] = s.c1[3] = 255;
    if (kind == 1 && c0 <= c1) {
        uint8_t index[16];
        int clear = 0;
        for (int i = 0; i < 16; ++i) { index[i] = bits >> (2 * i) & 3; clear += index[i] == 3; }
        if (clear) {
            if (clear == 16) { s.c0[0] = s.c0[1] = s.c0[2] = s.c0[3] = 0; memcpy(s.c1, s.c0, 4); memset(s.w, 0, 16); }
            else { astc_clear_texels(&s, index, out); return; }
        } else {
            for (int i = 0; i < 16; ++i) s.w[i] = dxt_order3[index[i]];
        }
        astc_block_line(t, s.c0, s.c1, s.w, ASTC_Q3, out);
        return;
    }
    uint64_t index = 0;
    if (kind == 5) {
        for (int i = 0; i < 6; ++i) index |= (uint64_t)in[2 + i] << (8 * i);
        uint64_t same = (index & 7) * 0x249249249249ull;
        if (!search && index != same && (in[0] != in[1])) { astc_dual_direct(&s, in, bits, index, out); return; }
    }
    for (int i = 0; i < 16; ++i) s.w[i] = dxt_order4[bits >> (2 * i) & 3];
    if (kind == 1) { astc_block_line(t, s.c0, s.c1, s.w, ASTC_Q4, out); return; }
    if (kind == 3) {
        for (int i = 0; i < 16; ++i) s.alpha[i] = (uint8_t)((in[i / 2] >> (4 * (i & 1)) & 15) * 17);
    } else {
        unsigned a0 = in[0], a1 = in[1];
        uint8_t pal[8] = { (uint8_t)a0, (uint8_t)a1, 0, 0, 0, 0, 0, 255 };
        if (a0 > a1) for (unsigned i = 1; i < 7; ++i) pal[1 + i] = (uint8_t)(((7 - i) * a0 + i * a1 + 3) / 7);
        else for (unsigned i = 1; i < 5; ++i) pal[1 + i] = (uint8_t)(((5 - i) * a0 + i * a1 + 2) / 5);
        for (int i = 0; i < 16; ++i) s.alpha[i] = pal[index >> (3 * i) & 7];
    }
    s.amin = s.amax = s.alpha[0];
    for (int i = 1; i < 16; ++i) {
        if (s.alpha[i] < s.amin) s.amin = s.alpha[i];
        if (s.alpha[i] > s.amax) s.amax = s.alpha[i];
    }
    if (s.amin == s.amax) {
        s.c0[3] = s.c1[3] = s.amin;
        astc_block_line(t, s.c0, s.c1, s.w, ASTC_Q4, out);
        return;
    }
    unsigned best = astc_dual_rgba(&s, out);
    uint8_t other[16];
    unsigned error = astc_single_rgba(&s, other);
    if (error < best) { best = error; memcpy(out, other, 16); }
    int grey = 0;                                      /* how far the endpoints are from grey: a bound for luminance */
    for (int c = 0; c < 2; ++c) { int d0 = s.c0[c] - s.c0[c + 1], d1 = s.c1[c] - s.c1[c + 1]; grey += d0 * d0 + d1 * d1; }
    if (grey < 600) {
        error = astc_dual_la(&s, 4, other);
        if (error < best) { best = error; memcpy(out, other, 16); }
        error = astc_dual_la(&s, 5, other);
        if (error < best) memcpy(out, other, 16);
    }
}

/* A rectangle of blocks, `pitch` bytes from one source row of blocks to the next; packed output. */
static inline void dxt_astc_convert(const dxt_astc_tables *t, int kind, int search, const uint8_t *in, uint32_t width,
    uint32_t height, uint32_t pitch, uint8_t *out)
{
    uint32_t bw = (width + 3) / 4, bh = (height + 3) / 4, step = kind == 1 ? 8 : 16;
    for (uint32_t y = 0; y < bh; ++y)
        for (uint32_t x = 0; x < bw; ++x, out += 16) dxt_astc_block(t, kind, search, in + (size_t)y * pitch + x * step, out);
}

#endif
