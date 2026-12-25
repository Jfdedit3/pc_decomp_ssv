/* Native rows of Havok's constraint solver 0x006BF520: the contact, friction and header rows of the inner loop, and
 * the step over all bodies that ends an iteration. The lifted function calls in at the head of either loop
 * (NATIVE_BLOCKS in tools/build_android.py); each kernel goes on until it meets a row it has no form for and hands
 * the position back, so rare rows stay lifted.
 * The arithmetic is that of the lifted x87 model: the original stores every vector component as a float, so one
 * operation per store is the same operation on floats; sums between two stores are double (a product of two
 * floats is exact there, so a fused multiply-add rounds like the separate steps). Where two NaNs could meet, the
 * operand order would decide, and the original has no fixed one: such a row goes to the lifted code. */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include <arm_neon.h>
#include <math.h>

extern int ss_native_kernel_mode(void);

#define HOST(va) ((uint8_t *)(uintptr_t)&MEM8(va))
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

/* A body's velocity accumulator, 0x80 bytes: linear at 0x10, angular at 0x20 (their fourth words belong to
 * others), inverse inertia and mass at 0x30. In registers while rows of the same pair follow each other. */
typedef struct { float32x4_t lin, ang, inv; } body;

static inline body body_load(const uint8_t *p) {
    return (body){ vld1q_f32((const float *)(p + 0x10)), vld1q_f32((const float *)(p + 0x20)), vld1q_f32((const float *)(p + 0x30)) };
}
static inline void store3(uint8_t *p, float32x4_t v) {
    vst1_f32((float *)p, vget_low_f32(v));
    vst1q_lane_f32((float *)(p + 8), v, 2);
}
static inline void body_store(uint8_t *p, body b) { store3(p + 0x10, b.lin); store3(p + 0x20, b.ang); }

/* One jacobian: direction and right side, arm of a, arm of b; the fourth words of the arms are the row's scalars. */
typedef struct { float32x4_t n, ra, rb; } jac;
static inline jac jac_load(const float *r) { return (jac){ vld1q_f32(r), vld1q_f32(r + 4), vld1q_f32(r + 8) }; }

static inline float32x4_t jac_terms(jac j, float32x4_t apart, body a, body b) {
    return vaddq_f32(vaddq_f32(vmulq_f32(b.ang, j.rb), vmulq_f32(a.ang, j.ra)), vmulq_f32(j.n, apart));
}
/* (x + y) + z in double, to float */
static inline float sum3(float32x4_t v) {
    return (float)(vpaddd_f64(vcvt_f64_f32(vget_low_f32(v))) + vgetq_lane_f64(vcvt_high_f64_f32(v), 0));
}
static inline float32x2_t sum3x2(float32x4_t v, float32x4_t w) {
    float64x2_t xy = vpaddq_f64(vcvt_f64_f32(vget_low_f32(v)), vcvt_f64_f32(vget_low_f32(w)));
    return vcvt_f32_f64(vaddq_f64(xy, vcvt_f64_f32(vget_low_f32(vzip2q_f32(v, w)))));
}
static inline float32x2_t last2(float32x4_t v, float32x4_t w) { return vget_high_f32(vzip2q_f32(v, w)); }

static inline void apply(jac j, float32x4_t impulse, body *a, body *b) {
    float32x4_t ma = vmulq_f32(a->inv, impulse), mb = vmulq_f32(b->inv, impulse);
    a->lin = vaddq_f32(a->lin, vmulq_laneq_f32(j.n, ma, 3));
    b->lin = vsubq_f32(b->lin, vmulq_laneq_f32(j.n, mb, 3));
    a->ang = vaddq_f32(a->ang, vmulq_f32(j.ra, ma));
    b->ang = vaddq_f32(b->ang, vmulq_f32(j.rb, mb));
}

/* Two rows with a 2x2 inverse: the errors, and the impulses that solve both rows together. */
static inline float32x2_t errors(jac j, jac k, body a, body b) {
    float32x4_t apart = vsubq_f32(a.lin, b.lin);
    return vsub_f32(last2(j.n, k.n), sum3x2(jac_terms(j, apart, a, b), jac_terms(k, apart, a, b)));
}
static inline float32x2_t solve2(jac j, jac k, float32x2_t error, float cross) {
    float64x2_t e = vcvt_f64_f32(error), own = vcvt_f64_f32(last2(j.rb, k.rb));
    return vcvt_f32_f64(vfmaq_n_f64(vmulq_f64(own, e), vextq_f64(e, e, 1), (double)cross));
}
static inline double squares(float32x2_t p) {
    float64x2_t d = vcvt_f64_f32(p);
    return vpaddd_f64(vmulq_f64(d, d));
}

/* At 0x006BF6CB: ebx row, esi and edi bodies, edx impulses (also in the local at esp + 0x1C). */
void ss_native_solver_rows(void) {
    if (ss_native_kernel_mode() != 1) return; /* verify mode runs lifted */
    struct recomp_cpu *cpu = void_cpu();
    uint32_t row = cpu->c_ebx, va = cpu->c_esi, vb = cpu->c_edi, imp = cpu->c_edx;
    const uint32_t first = row, bodies = MEM32(cpu->c_ebp + 0x10);
    if (UNLIKELY(va == vb)) return;
    uint8_t *pa = HOST(va), *pb = HOST(vb);
    body a = body_load(pa), b = body_load(pb);
    for (;;) {
        const float *r = (const float *)HOST(row);
        float *out = (float *)HOST(imp);
        uint32_t type = *(const uint8_t *)r;
        switch (type) {
        case 1: /* the next pair of bodies */
            body_store(pa, a); body_store(pb, b);
            va = bodies + ((uint32_t)((const uint16_t *)r)[2] << 7);
            vb = bodies + ((uint32_t)((const uint16_t *)r)[3] << 7);
            row += 0x10;
            if (UNLIKELY(va == vb)) goto out;
            pa = HOST(va); pb = HOST(vb);
            a = body_load(pa); b = body_load(pb);
            continue;
        case 2: row += ((const uint32_t *)r)[1]; continue;
        case 3: row += 0x10; continue;
        case 0x17: /* other inverse masses for this pair */
            a.inv = vld1q_f32(r); b.inv = vld1q_f32(r + 4);
            vst1q_f32((float *)(pa + 0x30), a.inv); vst1q_f32((float *)(pb + 0x30), b.inv);
            row += 0x20;
            continue;
        case 0x0F: case 0x10: case 0x11: case 0x12: { /* one contact row; one row with an impulse limit */
            jac j = jac_load(r);
            float error = r[3] - sum3(jac_terms(j, vsubq_f32(a.lin, b.lin), a, b));
            if (error >= 0.0f) {
                float p = error * r[7];
                if (type >= 0x11 && r[11] < out[0] + p) p = r[11] - out[0];
                if (UNLIKELY(p != p)) goto leave;
                apply(j, vdupq_n_f32(p), &a, &b);
                out[0] = p + out[0];
            } else if (UNLIKELY(error != error)) goto leave;
            imp += 4u * MEM8(0x00D290F0u + type);
            row += 0x30;
            continue;
        }
        case 0x13: case 0x14: { /* two contact rows: both, or the one that still pushes */
            jac j = jac_load(r), k = jac_load(r + 12);
            float32x2_t error = errors(j, k, a, b), p = solve2(j, k, error, r[24]);
            uint64_t push = vget_lane_u64(vreinterpret_u64_u32(vcgtz_f32(p)), 0);
            if (push == ~0ull) {
                apply(j, vdupq_lane_f32(p, 0), &a, &b);
                apply(k, vdupq_lane_f32(p, 1), &a, &b);
                vst1_f32(out, vadd_f32(p, vld1_f32(out)));
            } else {
                float32x2_t one = vmul_f32(error, last2(j.ra, k.ra));
                float second = vget_lane_f32(one, 1);
                if (!(uint32_t)push && !(second <= 0.0f)) {
                    if (UNLIKELY(second != second)) goto leave;
                    apply(k, vdupq_lane_f32(one, 1), &a, &b);
                    out[1] = second + out[1];
                } else if (vget_lane_f32(one, 0) > 0.0f) {
                    apply(j, vdupq_lane_f32(one, 0), &a, &b);
                    out[0] = vget_lane_f32(one, 0) + out[0];
                }
            }
            imp += 8;
            row += 0x70;
            continue;
        }
        case 0x15: { /* friction, two rows within a circle */
            jac j = jac_load(r), k = jac_load(r + 12);
            float32x2_t p = solve2(j, k, errors(j, k, a, b), r[24]);
            float limit2 = r[25] * r[25], len2 = (float)squares(p), scale = 1.0f;
            if (UNLIKELY(!(len2 < INFINITY))) goto leave;
            if (limit2 < len2) {
                scale = __builtin_sqrtf(limit2 / len2);
                p = vmul_n_f32(p, scale);
            }
            apply(j, vdupq_lane_f32(p, 0), &a, &b);
            apply(k, vdupq_lane_f32(p, 1), &a, &b);
            vst1_f32(out, vadd_f32(p, vld1_f32(out)));
            out[2] = scale;
            imp += 12;
            row += 0x70;
            continue;
        }
        case 0x16: { /* friction, two rows and a spin row within a sphere */
            jac j = jac_load(r), k = jac_load(r + 12);
            float32x4_t sa = vld1q_f32(r + 24), sb = vld1q_f32(r + 28);
            float32x2_t p = solve2(j, k, errors(j, k, a, b), r[32]);
            float q = r[27] * (r[31] - sum3(vaddq_f32(vmulq_f32(b.ang, sb), vmulq_f32(a.ang, sa))));
            float limit = r[33], len2 = (float)(squares(p) + (double)q * (double)q), scale = 1.0f;
            if (UNLIKELY(!(len2 < INFINITY))) goto leave;
            if (limit * limit < len2) {
                scale = 1.0f / __builtin_sqrtf(len2) * limit;
                p = vmul_n_f32(p, scale);
                q = q * scale;
            }
            q = r[34] * q;
            if (UNLIKELY(q != q)) goto leave;
            apply(j, vdupq_lane_f32(p, 0), &a, &b);
            apply(k, vdupq_lane_f32(p, 1), &a, &b);
            a.ang = vaddq_f32(a.ang, vmulq_f32(sa, vmulq_n_f32(a.inv, q)));
            b.ang = vaddq_f32(b.ang, vmulq_f32(sb, vmulq_n_f32(b.inv, q)));
            vst1_f32(out, vadd_f32(p, vld1_f32(out)));
            out[2] = q + out[2];
            out[3] = scale;
            imp += 16;
            row += 0x90;
            continue;
        }
        default: goto leave;
        }
    }
leave:
    if (row == first) return; /* nothing done: the lifted code takes this row */
    body_store(pa, a); body_store(pb, b);
out:
    cpu->c_ebx = row; cpu->c_esi = va; cpu->c_edi = vb; cpu->c_edx = imp;
    MEM32(cpu->c_esp + 0x1C) = imp;
}

/* old + factor * v in double, to float */
static inline float32x4_t step(float32x4_t old, float64x2_t factor, float32x4_t v) {
    return vcvt_high_f32_f64(vcvt_f32_f64(vfmaq_f64(vcvt_f64_f32(vget_low_f32(old)), factor, vcvt_f64_f32(vget_low_f32(v)))),
                             vfmaq_f64(vcvt_high_f64_f32(old), factor, vcvt_high_f64_f32(v)));
}
static inline int all3(uint32x4_t m) { return vminvq_u32(vsetq_lane_u32(~0u, m, 3)) != 0; }

/* At 0x006C512A: edx body, ebp + 8 the solver's settings; locals: 0x33 last iteration, 0x38 its factor, 0x5E0 the
 * gravity step. Kind 0 (moving, damped by the settings of its speed class) and kind 1 (keyframed) are done here. */
void ss_native_solver_bodies(void) {
    if (ss_native_kernel_mode() != 1) return;
    struct recomp_cpu *cpu = void_cpu();
    uint32_t at = cpu->c_edx, sp = cpu->c_esp, info = MEM32(cpu->c_ebp + 8);
    const int last = MEM8(sp + 0x33) != 0;
    const float *set = (const float *)HOST(info);
    const float rest = *(const float *)HOST(sp + 0x38);
    const float32x4_t gravity = vld1q_f32((const float *)HOST(sp + 0x5E0)), fixed = vld1q_f32((const float *)HOST(0x00D6D910u));
    const float64x2_t tau = vdupq_n_f64((double)set[12]);
    for (;; at += 0x80) {
        float *v = (float *)HOST(at);
        uint32_t kind = *(const uint8_t *)v;
        if (kind > 1) break;
        float32x4_t lin = vld1q_f32(v + 4), ang = vld1q_f32(v + 8), lin0 = vld1q_f32(v + 16), ang0 = vld1q_f32(v + 20);
        float32x4_t all = vaddq_f32(vaddq_f32(lin, ang), vaddq_f32(lin0, ang0));
        if (UNLIKELY(vminvq_u32(vceqq_f32(all, all)) == 0)) break; /* a NaN, or infinities that make one */
        if (kind == 0) {
            const float *c = (const float *)HOST(info + 0x64u + 28u * ((const uint32_t *)v)[1]);
            const float32x4_t wide = vdupq_n_f32(1000000.0f);
            float32x4_t l = vabsq_f32(lin), g = vabsq_f32(ang);
            float32x4_t speed = step(vmulq_n_f32(l, c[0]), vdupq_n_f64((double)c[1]), g);
            if (UNLIKELY(!all3(vandq_u32(vcltq_f32(l, wide), vcltq_f32(g, wide))))) lin = ang = vld1q_f32((const float *)HOST(0x00D6D960u));
            if (all3(vcleq_f32(speed, vdupq_n_f32(set[0])))) {
                if (all3(vcleq_f32(speed, vdupq_n_f32(c[3])))) lin = ang = vdupq_n_f32(0.0f);
                else { lin = vmulq_n_f32(lin, c[2]); ang = vmulq_n_f32(ang, c[2]); }
            }
        }
        float32x4_t dl = vsubq_f32(lin, lin0), da = vsubq_f32(ang, ang0);
        lin0 = step(lin0, tau, dl); ang0 = step(ang0, tau, da);
        if (last) {
            lin0 = vmulq_n_f32(lin0, rest); ang0 = vmulq_n_f32(ang0, rest);
        } else {
            dl = vaddq_f32(vaddq_f32(dl, lin0), kind ? fixed : gravity);
            da = vaddq_f32(da, ang0);
        }
        vst1q_f32(v + 4, dl); vst1q_f32(v + 8, da); vst1q_f32(v + 16, lin0); vst1q_f32(v + 20, ang0);
    }
    cpu->c_edx = at;
}
