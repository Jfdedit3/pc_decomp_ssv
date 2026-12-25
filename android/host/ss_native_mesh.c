/* Native forms for the narrow phase of Havok's extended triangle mesh: 0x005FBFC0 the child shape of a key (the
 * triangle), and the loop of 0x006E8C60 over the children of a mesh (0x006E8FF0-0x006E9B7A: the box of a child, with
 * the triangle's own box function 0x005FEE90 built in, swept, as integers for the sort).
 * The arithmetic is that of the lifted x87 model: a value the original stores is a float, everything between two
 * stores is double. One operation on two floats that is stored at once is done in float; a product of two floats is
 * exact in double, so a fused multiply-add there rounds like the separate steps. Minimum and maximum keep the
 * original's choice for equal and unordered values. */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"
#include "ss_native_mesh_ray.h"
#include <arm_neon.h>
#include <math.h>
#include <string.h>

extern int ss_native_kernel_mode(void);
extern void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal);

#define HOST(va) ((uint8_t *)(uintptr_t)&MEM8(va))
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define U32(p, at) (*(uint32_t *)((p) + (at)))
#define F32(p, at) ((float *)((p) + (at)))

/* ---------------------------------------------------------------- 0x005FBFC0 */
/* The child shape of the extended mesh, thiscall (key, buffer), for the key of a triangle: builds an hkpTriangleShape in
 * the buffer and returns it. Keys with the top bit set (other child shapes) and a missing buffer run lifted.
 * The fourth word of a corner is what the original's frame happens to hold there times the scale's fourth: kept. */
static inline float32x4_t corner(uint32_t va, const float *spare) {
    const float *p = (const float *)HOST(va);
    return vld1q_lane_f32(spare, vld1q_lane_f32(p + 2, vcombine_f32(vld1_f32(p), vdup_n_f32(0.0f)), 2), 3);
}
/* the part of the mesh and the number of the triangle in it */
static inline __attribute__((always_inline)) const uint8_t *mesh_part(const uint8_t *mesh, uint32_t key, uint32_t *index) {
    uint32_t bits = U32(mesh, 8);
    *index = (0xFFFFFFFFu >> (bits & 31)) & key;
    return U32(mesh, 0x44) == 1 ? mesh + 0x60 : HOST(U32(mesh, 0x40) + ((key >> ((32 - bits) & 31)) << 6));
}
/* the guest addresses of its corners; in a strip every second triangle is turned round */
static inline __attribute__((always_inline)) void mesh_corners(const uint8_t *part, uint32_t index, uint32_t *corners) {
    uint32_t flip = (uint32_t)(int32_t)(int8_t)part[0x39] & index, base = U32(part, 0x14), stride = U32(part, 0x18), i, j, k;
    int32_t second = (int16_t)(flip + 1), third = (int16_t)((flip ^ 1) + 1);
    const uint8_t *at = HOST(U32(part, 0x34) * index + U32(part, 0x30));
    if (part[0x38] == 1) {
        const uint16_t *p = (const uint16_t *)at;
        i = p[0]; j = p[second]; k = p[third];
    } else {
        const uint32_t *p = (const uint32_t *)at;
        i = p[0]; j = p[second]; k = p[third];
    }
    corners[0] = i * stride + base; corners[1] = j * stride + base; corners[2] = k * stride + base;
}
static inline __attribute__((always_inline)) void triangle_build(const uint8_t *mesh, uint32_t key, uint8_t *out, uint8_t *frame, float32x4_t scale) {
    uint32_t index, at[3];
    const uint8_t *part = mesh_part(mesh, key, &index);
    mesh_corners(part, index, at);
    float32x4_t p = vmulq_f32(corner(at[0], F32(frame, 0x4C)), scale);
    float32x4_t q = vmulq_f32(corner(at[1], F32(frame, 0x1C)), scale);
    float32x4_t r = vmulq_f32(corner(at[2], F32(frame, 0x3C)), scale);
    float32x4_t push = vld1q_f32(F32(part, 0x20)); /* the extrusion; the flag says that it is not zero */
    vst1q_f32(F32(out, 0x20), p); vst1q_f32(F32(out, 0x30), q); vst1q_f32(F32(out, 0x40), r); vst1q_f32(F32(out, 0x50), push);
    vst1q_lane_f32(F32(frame, 0x4C), p, 3); vst1q_lane_f32(F32(frame, 0x1C), q, 3);
    float64x2_t xy = vcvt_f64_f32(vget_low_f32(push)), z = vcvt_high_f64_f32(push);
    uint32_t some = vpaddd_f64(vmulq_f64(xy, xy)) + vgetq_lane_f64(vmulq_f64(z, z), 0) > 0.0;
    uint32_t material = U32(mesh, 0x54) ? MEM16(U32(mesh, 0x50) + 2u * (U32(part, 0x3C) + index)) : 0;
    U32(out, 0) = 0x00BE5A14u;             /* the vtable */
    *(uint16_t *)(out + 6) = 1;            /* one reference */
    U32(out, 8) = 0; U32(out, 0xC) = 4;
    U32(out, 0x10) = U32(mesh, 0xA0);
    U32(out, 0x14) = material | (uint32_t)mesh[0x5C] << 16 | some << 24;
}

/* native-lib-verify=1: the lifted result stays */
static __attribute__((noinline, cold)) void triangle_verify(void (*lifted)(void), struct recomp_cpu *cpu, uint32_t sp, uint32_t out, uint8_t *frame, float32x4_t scale) {
    uint32_t own[24], was[24], spare0 = U32(frame, 0x4C), spare1 = U32(frame, 0x1C);
    memcpy(was, HOST(out), sizeof was);
    triangle_build(HOST(cpu->c_ecx), MEM32(sp + 4), HOST(out), frame, scale);
    memcpy(own, HOST(out), sizeof own);
    memcpy(HOST(out), was, sizeof was);
    U32(frame, 0x4C) = spare0; U32(frame, 0x1C) = spare1;
    lifted();
    ss_native_kernel_verified(6, 0x005FBFC0u, !memcmp(own, HOST(out), sizeof own) && cpu->c_eax == out && cpu->c_esp == sp + 12);
}

void ss_native_mesh_triangle(void (*lifted)(void)) {
    int mode = ss_native_kernel_mode();
    struct recomp_cpu *cpu = void_cpu();
    uint32_t sp = cpu->c_esp;
    const uint32_t *arg = (const uint32_t *)HOST(sp);
    const uint8_t *mesh = HOST(cpu->c_ecx);
    uint32_t key = arg[1], out = arg[2];
    uint8_t *frame = HOST(((sp - 4) & ~15u) - 0x160u);
    float32x4_t scale = vld1q_f32(F32(mesh, 0x10));
    if (UNLIKELY(!mode || (int32_t)key < 0 || !out || !vminvq_u32(vceqq_f32(scale, scale)))) { lifted(); return; }
    if (UNLIKELY(mode == 2)) { triangle_verify(lifted, cpu, sp, out, frame, scale); return; }
    triangle_build(mesh, key, HOST(out), frame, scale);
    cpu->c_eax = out;
    cpu->c_esp = sp + 12;
}

/* ---------------------------------------------------------------- a ray at one triangle of the mesh */
/* What 0x006EB020 does at a leaf (ss_native_mopp.c), without its four calls: the child shape of the key 0x005FBFC0, its
 * collision filter word 0x005FC420, the group filter 0x00606110 and 0x005FFBC0, the ray against the triangle. The steps
 * and their order are those of the originals: double, and float where they store one. The mopp code asks
 * ss_native_mesh_ray_open once per ray; keys with the top bit set stay with the calls. */
static inline __attribute__((always_inline)) float32x4_t corner3(uint32_t va) {
    const float *p = (const float *)HOST(va);
    return vld1q_lane_f32(p + 2, vcombine_f32(vld1_f32(p), vdup_n_f32(0.0f)), 2);
}

int ss_native_mesh_ray_open(ss_mesh_ray *r, uint32_t self) {
    uint32_t mesh = MEM32(self + 0x64), filter = MEM32(self + 0x44), out = MEM32(self + 0x58);
    if (!out || MEM32(MEM32(mesh) + 0x14) != 0x005FBFC0u || MEM32(MEM32(mesh) + 0x10) != 0x005FC420u ||
        (filter && MEM32(MEM32(filter)) != 0x00606110u)) return 0;
    r->scale = vld1q_f32(F32(HOST(mesh), 0x10));
    if (!vminvq_u32(vceqq_f32(r->scale, r->scale))) return 0;
    r->mesh = HOST(mesh); r->run = HOST(self); r->out = HOST(out);
    r->mask = MEM32(self + 0x68); r->info = MEM32(self + 0x40); r->filter = filter != 0;
    r->groups = filter ? MEM32(filter - 0x10 + 4 * (r->info & 31) + 0x34) : 0;
    for (int i = 0; i < 3; ++i) { r->from[i] = MEMF(self + 0x20 + 4 * i); r->to[i] = MEMF(self + 0x30 + 4 * i); }
    return 1;
}

/* the filter word of the triangle against that of the ray */
static inline __attribute__((always_inline)) int ray_filter(const ss_mesh_ray *r, const uint8_t *part, uint32_t index) {
    uint32_t a = r->info, b = U32(part, 4);
    if (b) {
        const uint8_t *at = HOST(*(const uint16_t *)(part + 8) * index + b);
        uint32_t n = part[1] == 1 ? *at : *(const uint16_t *)at;
        uint32_t word = n * (uint32_t)(int32_t)*(const int16_t *)(part + 2) + U32(part, 0xC);
        b = word ? MEM32(word) : 0;
    }
    if (a >> 16 && a >> 16 == b >> 16) return ((b >> 5 ^ a) & 0x3E0) && ((a >> 5 ^ b) & 0x3E0);
    return r->groups >> (b & 31) & 1;
}

void ss_native_mesh_ray(const ss_mesh_ray *r, uint32_t key) {
    uint32_t index, at[3];
    const uint8_t *part = mesh_part(r->mesh, key, &index);
    if (r->filter && !ray_filter(r, part, index)) return;
    mesh_corners(part, index, at);
    float32x4_t v0 = vmulq_f32(corner3(at[0]), r->scale), v1 = vmulq_f32(corner3(at[1]), r->scale), v2 = vmulq_f32(corner3(at[2]), r->scale);
    float64x2_t oxy = vcvt_f64_f32(vget_low_f32(v0)), oz = vcvt_high_f64_f32(v0);
    float64x2_t axy = vsubq_f64(vcvt_f64_f32(vget_low_f32(v1)), oxy), az = vsubq_f64(vcvt_high_f64_f32(v1), oz);
    float64x2_t bxy = vsubq_f64(vcvt_f64_f32(vget_low_f32(v2)), oxy), bz = vsubq_f64(vcvt_high_f64_f32(v2), oz);
    float64x2_t nxy = vsubq_f64(vmulq_f64(vextq_f64(axy, az, 1), vzip1q_f64(bz, bxy)), vmulq_f64(vzip1q_f64(az, axy), vextq_f64(bxy, bz, 1)));
    double nx = vgetq_lane_f64(nxy, 0), ny = vgetq_lane_f64(nxy, 1);
    double nz = vgetq_lane_f64(axy, 0) * vgetq_lane_f64(bxy, 1) - vgetq_lane_f64(bxy, 0) * vgetq_lane_f64(axy, 1);
    double x0 = vgetq_lane_f64(oxy, 0), y0 = vgetq_lane_f64(oxy, 1), z0 = vgetq_lane_f64(oz, 0);
    double px = r->from[0], py = r->from[1], pz = r->from[2], qx = r->to[0], qy = r->to[1], qz = r->to[2];
    double plane = nx * x0 + nz * z0 + ny * y0;
    double a = nz * pz + nx * px + ny * py - plane, b = nz * qz + ny * qy + nx * qx - plane;
    if (a * b >= 0.0 && (a != 0.0 || b == 0.0)) return; /* both ends on one side */
    double t = a / (a - b);
    if (!(t < (double)*F32(r->out, 0x10))) return;      /* behind the nearest hit so far */
    float edge = (float)((nz * nz + ny * ny + nx * nx) * (double)MEMF(0x00BAAA24u));
    double s = 1.0 - t, hx = px * s + qx * t, hy = qy * t + py * s, hz = t * qz + s * pz;
    float gx = (float)hx, gy = (float)hy, gz = (float)hz, ux = (float)(x0 - hx), uy = (float)(y0 - hy), uz = (float)(z0 - hz);
    double wx = (double)vgetq_lane_f32(v1, 0) - hx, wy = (double)vgetq_lane_f32(v1, 1) - hy, wz = (double)vgetq_lane_f32(v1, 2) - hz;
    float wf = (float)wz, cx = (float)(wz * uy - wy * uz);
    if (!((ux * wy - uy * wx) * nz + (uz * wx - (double)wf * ux) * ny + cx * nx >= edge)) return;
    double ky = (double)vgetq_lane_f32(v2, 1) - gy, kz = (double)vgetq_lane_f32(v2, 2) - gz;
    float mx = (float)((double)vgetq_lane_f32(v2, 0) - gx), my = (float)ky, mz = (float)kz;
    float dx = (float)(kz * wy - ky * wf), dy = (float)((double)wf * mx - mz * wx);
    if (!((wx * my - wy * mx) * nz + dy * ny + dx * nx >= edge)) return;
    double ex = (double)my * uz - (double)mz * uy, ey = (double)mz * ux - (double)uz * mx, ez = (double)mx * uy - (double)my * ux;
    if (!(ez * nz + ey * ny + ex * nx >= edge)) return;

    int front = (float)a > 0.0f;
    float ox = (float)(front ? nx : -nx), oy = (float)(front ? ny : -ny), oz_ = (float)(front ? nz : -nz), part_of = (float)t;
    double square = (double)oz_ * oz_ + ((double)oy * oy + (double)ox * ox), unit = square == 0.0 ? 0.0 : 1.0 / sqrt(square);
    float *out = F32(r->out, 0);
    uint32_t depth = U32(r->out, 0x40);
    out[4] = part_of;
    out[0] = (float)(unit * ox); out[1] = (float)(unit * oy); out[2] = (float)(unit * oz_); out[3] = (float)(unit * 0.0);
    U32(r->out, 4 * (depth + 1) + 0x20) = 0xFFFFFFFFu; U32(r->out, 4 * depth + 0x20) = key;
    r->run[0x50] = 1; *F32(r->run, 0x54) = part_of;
}

/* ---------------------------------------------------------------- the loop of 0x006E8C60 */
static inline float32x4_t narrow(float64x2_t lo, float64x2_t hi) { return vcvt_high_f32_f64(vcvt_f32_f64(lo), hi); }
static inline float32x4_t lower(float32x4_t a, float32x4_t b) { return vbslq_f32(vcgtq_f32(a, b), b, a); } /* a > b ? b : a */
static inline float32x4_t upper(float32x4_t a, float32x4_t b) { return vbslq_f32(vcltq_f32(a, b), b, a); } /* a < b ? b : a */

/* A transform, four columns: x and y of column i in m[i], z in m[i + 4]. */
static inline void columns(const float *t, float64x2_t *m) {
    for (int i = 0; i < 4; ++i) {
        float32x4_t c = vld1q_f32(t + 4 * i);
        m[i] = vcvt_f64_f32(vget_low_f32(c)); m[i + 4] = vcvt_high_f64_f32(c);
    }
}
/* ((z * c2 + y * c1) + x * c0) + c3, the fourth word 0: the original's vertex transform 0x0065F800 */
static inline float32x4_t vertex(const float64x2_t *m, const float *p) {
    float64x2_t xy = vcvt_f64_f32(vld1_f32(p)), z = vcvt_f64_f32(vld1_dup_f32(p + 2));
    float64x2_t a = vaddq_f64(vfmaq_laneq_f64(vfmaq_laneq_f64(vmulq_f64(m[2], z), m[1], xy, 1), m[0], xy, 0), m[3]);
    float64x2_t b = vaddq_f64(vfmaq_laneq_f64(vfmaq_laneq_f64(vmulq_f64(m[6], z), m[5], xy, 1), m[4], xy, 0), m[7]);
    return vsetq_lane_f32(0.0f, narrow(a, b), 3);
}
/* hkpTriangleShape::getAabb, 0x005FEE90 */
static inline __attribute__((always_inline)) void triangle_box(const uint8_t *shape, const uint8_t *transform, float tolerance, float32x4_t *low, float32x4_t *high) {
    float64x2_t m[8];
    columns(F32(transform, 0), m);
    float32x4_t a = vertex(m, F32(shape, 0x20)), b = vertex(m, F32(shape, 0x30)), c = vertex(m, F32(shape, 0x40));
    float32x4_t lo = lower(c, vbslq_f32(vcltq_f32(a, b), a, b)), hi = upper(c, vbslq_f32(vcltq_f32(b, a), a, b));
    float32x4_t push = vld1q_f32(F32(shape, 0x50)), grow = vdupq_n_f32(*F32(shape, 0x10) + tolerance);
    *low = vsubq_f32(lower(vaddq_f32(push, lo), lo), grow);
    *high = vaddq_f32(upper(vaddq_f32(hi, push), hi), grow);
}

static void call_guest(struct recomp_cpu *cpu, uint32_t va, uint32_t sp) {
    MEM32(sp - 4) = RECOMP_RETADDR;
    cpu->c_esp = sp - 4;
    if (va == 0x005FBFC0u) sub_005FBFC0();
    else { recomp_func_t fn = void_resolve(va); fn(); }
}
/* ((x * c0 + y * c1) + z * c2) + c3, the fourth word 0 */
static inline float32x4_t turn(const float64x2_t *m, float32x4_t v) {
    float64x2_t xy = vcvt_f64_f32(vget_low_f32(v)), z = vcvt_high_f64_f32(v);
    float64x2_t a = vaddq_f64(vfmaq_laneq_f64(vfmaq_laneq_f64(vmulq_laneq_f64(m[0], xy, 0), m[1], xy, 1), m[2], z, 0), m[3]);
    float64x2_t b = vaddq_f64(vfmaq_laneq_f64(vfmaq_laneq_f64(vmulq_laneq_f64(m[4], xy, 0), m[5], xy, 1), m[6], z, 0), m[7]);
    return vsetq_lane_f32(0.0f, narrow(a, b), 3);
}
/* A bound stays where it is beyond the point, else it becomes the point. */
static inline void include(float32x4_t *lo, float32x4_t *hi, float32x4_t p) {
    *lo = vbslq_f32(vcgtq_f32(p, *lo), *lo, p);
    *hi = vbslq_f32(vcgtq_f32(*hi, p), *hi, p);
}
/* (corner + offset) * scale, held between zero and top; an unordered value becomes top */
static inline float32x4_t scaled(float32x4_t corner, float32x4_t offset, float32x4_t scale, float32x4_t top, float32x4_t zero) {
    float32x4_t v = vmulq_f32(vaddq_f32(offset, corner), scale);
    v = vbslq_f32(vcgtq_f32(top, v), v, top);
    return vbslq_f32(vcltq_f32(zero, v), v, zero);
}

/* At 0x006E8FF0, the head of the loop (edi the output record + 0x18, esi the query; locals: 0x20 index, 0x28 count,
 * 0x580 keys). Returns 1 when all children are done (the lifted code goes on at 0x006E9B80), 2 with a child whose box
 * is made but not finite (it goes on at 0x006E9046 with this child), 0 when nothing was done. */
int ss_native_pair_boxes(void) {
    if (ss_native_kernel_mode() != 1) return 0; /* verify mode: the calls cannot be repeated */
    struct recomp_cpu *cpu = void_cpu();
    if (UNLIKELY(cpu->c_fpu_cw & 0xC00)) return 0; /* the integers below round to nearest */
    const uint32_t sp = cpu->c_esp;
    uint8_t *f = HOST(sp);
    const uint8_t *query = HOST(cpu->c_esi), *space = HOST(U32(query, 8)), *motion = HOST(U32(f, 0x1A0));
    const uint32_t mesh = U32(f, 0xF8), child = MEM32(MEM32(mesh) + 0x14), count = U32(f, 0x28), swept = U32(f, 0x13C);
    const int32_t steps = (int32_t)U32(f, 0x2B0);
    float64x2_t first[8], second[8];
    if (swept) { columns(F32(f, 0x300), first); columns(F32(f, 0x2C0), second); }
    for (uint32_t i = U32(f, 0x20), rec = cpu->c_edi;;) {
        const uint32_t key = U32(f, 0x580 + 4u * i);
        float32x4_t lo, hi;
        cpu->c_ebx = key; cpu->c_edi = rec;
        U32(f, -4) = sp + 0x340; U32(f, -8) = key;
        cpu->c_ecx = mesh;
        call_guest(cpu, child, sp - 8);
        const uint32_t shape = cpu->c_eax, box = MEM32(MEM32(shape) + 0x1C), transform = MEM32(U32(f, 0x7C) + 8);
        if (box == 0x005FEE90u) {
            triangle_box(HOST(shape), HOST(transform), *F32(space, 4), &lo, &hi);
        } else {
            U32(f, -4) = sp + 0xA0; U32(f, -8) = U32(space, 4); U32(f, -12) = transform;
            cpu->c_ecx = shape;
            call_guest(cpu, box, sp - 12);
            lo = vld1q_f32(F32(f, 0xA0)); hi = vld1q_f32(F32(f, 0xB0));
        }
        if (swept) {
            const float32x4_t half = vdupq_n_f32(0.5f);
            float32x4_t size = vmulq_f32(vsubq_f32(hi, lo), half), centre = vmulq_f32(vaddq_f32(hi, lo), half);
            float64x2_t xy = vcvt_f64_f32(vget_low_f32(size)), z = vcvt_high_f64_f32(size);
            float len2 = (float)(vpaddd_f64(vmulq_f64(xy, xy)) + vgetq_lane_f64(vmulq_f64(z, z), 0));
            if (UNLIKELY(!(len2 < INFINITY) || !(vmaxvq_f32(vabsq_f32(centre)) < INFINITY))) {
                vst1q_f32(F32(f, 0xA0), lo); vst1q_f32(F32(f, 0xB0), hi);
                U32(f, 0x20) = i;
                return 2;
            }
            float32x4_t mid = turn(first, centre);
            lo = hi = centre;
            include(&lo, &hi, turn(second, mid));
            if (steps > 0) {
                float32x4_t pivot = vld1q_f32(F32(motion, 0x80)), way = vsubq_f32(mid, pivot);
                for (int32_t k = 0; k < steps; ++k) {
                    float64x2_t m[8];
                    const float *t = F32(f, 0x1B0 + 0x40 * k);
                    columns(t, m);
                    include(&lo, &hi, turn(m, vaddq_f32(vmulq_n_f32(way, t[15]), pivot)));
                }
            }
            float len = __builtin_sqrtf(len2);
            float64x2_t more = vdupq_n_f64((double)*F32(motion, 0x9C) * (double)len);
            size = lower(narrow(vaddq_f64(xy, more), vaddq_f64(z, more)), vdupq_n_f32(len));
            lo = vsubq_f32(lo, size); hi = vaddq_f32(size, hi);
        }
        const float32x4_t scale = vld1q_f32(F32(space, 0x40)), top = vld1q_f32((const float *)HOST(0x00D270E0u)), zero = vld1q_f32((const float *)HOST(0x00D6D910u));
        lo = scaled(lo, vld1q_f32(F32(space, 0x20)), scale, top, zero);
        hi = scaled(hi, vld1q_f32(F32(space, 0x30)), scale, top, zero);
        int32x4_t low = vcvtnq_s32_f32(lo), high = vcvtnq_s32_f32(hi);
        vst1q_u32((uint32_t *)HOST(rec - 0x18), vsetq_lane_u32(key, vreinterpretq_u32_s32(low), 3));
        vst1q_s32((int32_t *)HOST(rec - 8), high);
        rec += 0x20;
        if ((int32_t)++i < (int32_t)count) continue;
        cpu->c_edi = rec;
        U32(f, 0x20) = i;
        *F32(f, 0x14) = vgetq_lane_f32(hi, 3); /* three bytes of it go on as the padding of an argument */
        cpu->c_ecx = U32(f, 0x2C) = (uint32_t)vgetq_lane_s32(high, 3); U32(f, 0xE8) = (uint32_t)vgetq_lane_s32(low, 1);
        return 1;
    }
}
