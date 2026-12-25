/* Native forms of Havok's two MOPP interpreters (the bounding volume tree of a triangle mesh).
 * 0x006EA320 hkpMoppObbVirtualMachine: integer box query, appends the keys of the leaves to an array.
 * 0x006EB020 hkpMoppLongRayVirtualMachine: ray query, calls the shape of every leaf it reaches.
 * The originals recurse into one half of a split and go on with the other; here the other half waits on a
 * local stack, so leaves come in the same order. The ray code keeps the lifted x87 model: every value the
 * original stores is a float, everything between two stores is double. One add, subtract, multiply or divide
 * of two floats gives the same float in either format, so such steps are done in float. */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"
#include "ss_native_mesh_ray.h"
#include <arm_neon.h>
#include <stdlib.h>
#include <string.h>

extern int ss_native_kernel_mode(void);
extern void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal);

#define HOST(va) ((uint8_t *)(uintptr_t)&MEM8(va))
#define GUEST(p) ((uint32_t)((const uint8_t *)(p) - HOST(0)))
#define BE16(p) ((uint32_t)(p)[0] << 8 | (p)[1])
#define BE24(p) (BE16(p) << 8 | (p)[2])
#define BE32(p) (BE24(p) << 8 | (p)[3])
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define DEPTH 48
#define SPACES 20

static inline int32x4_t code_bytes(const uint8_t *pc) { /* pc[1], pc[2], pc[3], 0 */
    uint32_t w;
    memcpy(&w, pc, 4);
    return vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(vmovl_u8(vcreate_u8(w >> 8)))));
}

/* ---------------------------------------------------------------- 0x006EA320 */
typedef struct { int32_t hi[4], lo[4], off[4]; } obb_space; /* first 0x30 bytes of the guest's query */
typedef struct { const uint8_t *pc; const obb_space *q; uint32_t prim, shift, chunk; } obb_wait;
typedef struct { uint32_t self, array, mask, frame; void (*lifted)(void); struct recomp_cpu *cpu; } obb_run;

static __attribute__((noinline)) void obb_reserve(const obb_run *r, uint32_t depth) {
    uint32_t e = r->frame - 0x290u * depth;
    MEM32(e - 4) = 4u; MEM32(e - 8) = r->array; MEM32(e - 12) = RECOMP_RETADDR;
    r->cpu->c_esp = e - 12;
    sub_006620A0();
}

/* An opcode the original only reports: let the lifted code do that from here. */
static __attribute__((noinline, cold)) void obb_odd(const obb_run *r, const uint8_t *pc, const obb_space *q, uint32_t prim,
                                                    uint32_t shift, uint32_t chunk, uint32_t depth) {
    uint32_t e = r->frame - 0x290u * depth - 0x60u;
    memcpy(HOST(e), q, sizeof *q);
    MEM32(e + 0x2C) = prim; MEM32(e + 0x30) = shift; MEM32(e + 0x34) = 0;
    MEM32(e - 4) = chunk; MEM32(e - 8) = GUEST(pc); MEM32(e - 12) = e; MEM32(e - 16) = RECOMP_RETADDR;
    r->cpu->c_ecx = r->self; r->cpu->c_esp = e - 16;
    r->lifted();
}

static void obb_walk(const obb_run *r, const uint8_t *pc, const obb_space *q, uint32_t prim, uint32_t shift,
                     uint32_t chunk, uint32_t depth) {
    obb_wait wait[DEPTH];
    obb_space own[SPACES];
    uint32_t n = 0, spaces = 0; /* own[] slots in use by q and the waiting halves */
    for (;;) {
        uint32_t op = pc[0];
        int32_t hi, lo, c1, c2;
        uint32_t left, right;
        switch (op) {
        case 0x10: case 0x11: case 0x12:
            hi = q->hi[op - 0x10]; lo = q->lo[op - 0x10]; c1 = pc[1]; c2 = pc[2];
            goto split;
        case 0x13: hi = q->hi[2] + q->hi[1]; lo = q->lo[2] + q->lo[1]; goto twice;
        case 0x14: hi = q->hi[1] - q->lo[2]; lo = q->lo[1] - q->hi[2]; goto twice_less;
        case 0x15: hi = q->hi[2] + q->hi[0]; lo = q->lo[2] + q->lo[0]; goto twice;
        case 0x16: hi = q->hi[0] - q->lo[2]; lo = q->lo[0] - q->hi[2]; goto twice_less;
        case 0x17: hi = q->hi[1] + q->hi[0]; lo = q->lo[1] + q->lo[0]; goto twice;
        case 0x18: hi = q->hi[0] - q->lo[1]; lo = q->lo[0] - q->hi[1]; goto twice_less;
        case 0x19:
            hi = q->hi[2] + q->hi[1] + q->hi[0]; lo = q->lo[2] + q->lo[1] + q->lo[0];
            c1 = 3 * pc[1]; c2 = 3 * pc[2];
            goto split;
        case 0x1A:
            hi = q->hi[1] - q->lo[2] + q->hi[0]; lo = q->lo[1] - q->hi[2] + q->lo[0];
            c1 = 3 * (pc[1] - 0x55); c2 = 3 * (pc[2] - 0x55);
            goto split;
        case 0x1B:
            hi = q->hi[2] - q->lo[1] + q->hi[0]; lo = q->lo[2] - q->hi[1] + q->lo[0];
            c1 = 3 * (pc[1] - 0x55); c2 = 3 * (pc[2] - 0x55);
            goto split;
        case 0x1C:
            hi = q->hi[0] - q->lo[2] - q->lo[1]; lo = q->lo[0] - q->hi[2] - q->hi[1];
            c1 = 3 * (pc[1] - 0xAA); c2 = 3 * (pc[2] - 0xAA);
            goto split;
        twice: c1 = 2 * pc[1]; c2 = 2 * pc[2]; goto split;
        twice_less: c1 = 2 * pc[1] - 0xFF; c2 = 2 * pc[2] - 0xFF;
        split:
            right = pc[3]; pc += 4;
            if (hi > c2) {
                if (lo >= c1) { pc += right; continue; }
                left = 0;
                break;
            }
            if (lo < c1) continue;
            goto done;
        case 0x20: case 0x21: case 0x22:
            c1 = pc[1]; right = pc[2]; pc += 3;
            if (q->hi[op - 0x20] <= c1) continue;
            if (q->lo[op - 0x20] > c1) { pc += right; continue; }
            left = 0;
            break;
        case 0x23: case 0x24: case 0x25:
            c1 = pc[1]; c2 = pc[2]; hi = q->hi[op - 0x23]; lo = q->lo[op - 0x23];
            left = BE16(pc + 3); right = BE16(pc + 5); pc += 7;
            if (hi <= c2) {
                if (lo >= c1) goto done;
                pc += left;
                continue;
            }
            if (lo >= c1) { pc += right; continue; }
            break;
        case 0x26: case 0x27: case 0x28:
            if (q->hi[op - 0x26] < pc[1] || q->lo[op - 0x26] >= pc[2]) goto done;
            pc += 3;
            continue;
        case 0x29: case 0x2A: case 0x2B: {
            uint32_t axis = r->self + 4u * (op - 0x29);
            if ((int32_t)MEM32(axis + 0x10) < (int32_t)BE24(pc + 1) || (int32_t)MEM32(axis + 0x20) > (int32_t)BE24(pc + 4)) goto done;
            pc += 7;
            continue;
        }
        case 0x05: pc += 2 + pc[1]; continue;
        case 0x06: pc += 3 + BE16(pc + 1); continue;
        case 0x07: pc += 4 + BE24(pc + 1); continue;
        case 0x0C:
            chunk = BE16(pc + 1);
            pc = HOST(MEM32(MEM32(r->self + 0x30) + 0x20) + (chunk << 9));
            continue;
        case 0x01: case 0x02: case 0x03: case 0x04: {
            if (UNLIKELY(spaces == SPACES)) { obb_walk(r, pc, q, prim, shift, chunk, depth + n); goto done; }
            obb_space *to = &own[spaces++];
            shift += op;
            int32x4_t down = vdupq_n_s32(-(int32_t)((16u - shift) & 31u));
            int32x4_t off = vshlq_s32(vaddq_s32(vld1q_s32(q->off), code_bytes(pc)), vdupq_n_s32((int32_t)op));
            vst1q_s32(to->off, off);
            vst1q_s32(to->lo, vsubq_s32(vshlq_s32(vld1q_s32((const int32_t *)HOST(r->self + 0x20)), down), off));
            vst1q_s32(to->hi, vaddq_s32(vsubq_s32(vshlq_s32(vld1q_s32((const int32_t *)HOST(r->self + 0x10)), down), off), vdupq_n_s32(1)));
            q = to; pc += 4;
            continue;
        }
        case 0x09: prim += pc[1]; pc += 2; continue;
        case 0x0A: prim += BE16(pc + 1); pc += 3; continue;
        case 0x0B: prim = BE32(pc + 1); pc += 5; continue;
        case 0x0D: pc += 5; continue;
        case 0x60: case 0x61: case 0x62: case 0x63: pc += 2; continue; /* a property nobody reads */
        case 0x64: case 0x65: case 0x66: case 0x67: pc += 3; continue;
        case 0x68: case 0x69: case 0x6A: case 0x6B: pc += 5; continue;
        case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
        case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            left = op - 0x30; goto leaf;
        case 0x50: left = pc[1]; goto leaf;
        case 0x51: left = BE16(pc + 1); goto leaf;
        case 0x52: left = BE24(pc + 1); goto leaf;
        case 0x53: left = BE32(pc + 1);
        leaf: {
            uint32_t array = r->array, size = MEM32(array + 4);
            if (UNLIKELY(size == (MEM32(array + 8) & 0x3FFFFFFFu))) { obb_reserve(r, depth + n); size = MEM32(array + 4); }
            uint32_t at = MEM32(array) + 4u * size;
            MEM32(array + 4) = size + 1u;
            MEM32(at) = (r->mask & chunk << 8) | (prim + left);
            goto done;
        }
        case 0x00: goto done;
        default: obb_odd(r, pc, q, prim, shift, chunk, depth + n); goto done;
        }
        /* both halves: the left one first */
        if (UNLIKELY(n == DEPTH)) {
            obb_walk(r, pc + left, q, prim, shift, chunk, depth + n + 1);
            pc += right;
            continue;
        }
        wait[n++] = (obb_wait){ pc + right, q, prim, shift, chunk };
        pc += left;
        continue;
    done:
        if (!n) return;
        --n;
        pc = wait[n].pc; prim = wait[n].prim; shift = wait[n].shift; chunk = wait[n].chunk;
        if (q != wait[n].q) {
            q = wait[n].q;
            uintptr_t slot = (uintptr_t)q - (uintptr_t)own;
            spaces = slot < sizeof own ? (uint32_t)(slot / sizeof *own) + 1u : 0u;
        }
    }
}

/* thiscall { result array, ..., box, code, key mask }, arguments: query, code address, chunk */
void ss_native_mopp_obb(void (*lifted)(void)) {
    int mode = ss_native_kernel_mode();
    struct recomp_cpu *cpu = void_cpu();
    uint32_t sp = cpu->c_esp, self = cpu->c_ecx;
    if (!mode || !MEM8(0x00D6F400u)) { lifted(); return; }
    uint32_t query = MEM32(sp + 4), code = MEM32(sp + 8), chunk = MEM32(sp + 12);
    obb_run r = { self, MEM32(self), MEM32(self + 0x34), ((sp - 4) & ~15u) - 0x270u, lifted, cpu };
    uint32_t before = mode == 2 ? MEM32(r.array + 4) : 0;
    obb_walk(&r, HOST(code), (const obb_space *)HOST(query), MEM32(query + 0x2C), MEM32(query + 0x30), chunk, 0);
    if (mode == 1) {
        cpu->c_esp = sp + 16; /* eax, ecx, edx are scratch: no caller reads them */
        return;
    }
    /* verify: take the keys back and let the lifted code append them again; its result stays */
    uint32_t after = MEM32(r.array + 4), count = after - before, *keys = malloc(4u * count + 4u);
    if (keys) memcpy(keys, HOST(MEM32(r.array) + 4u * before), 4u * count);
    MEM32(r.array + 4) = before;
    MEM32(sp + 4) = query; MEM32(sp + 8) = code; MEM32(sp + 12) = chunk;
    cpu->c_ecx = self; cpu->c_esp = sp;
    lifted();
    if (keys) ss_native_kernel_verified(5, 0x006EA320u, MEM32(r.array + 4) == after && cpu->c_esp == sp + 16 &&
                                        !memcmp(keys, HOST(MEM32(r.array) + 4u * before), 4u * count));
    free(keys);
}

/* ---------------------------------------------------------------- 0x006EB020 */
typedef struct { float off[4]; uint32_t shift; float scale; uint32_t prim; } ray_space; /* first 0x1C bytes of the guest's query */
typedef struct {
    const uint8_t *pc;
    float *seg;                                     /* from xyzw, to xyzw */
    const ray_space *q;
    uint32_t prim, chunk, axis, high;
    float u0, u1, limit;                            /* distances of both ends to the waiting half's plane */
    float __attribute__((aligned(16))) near_[8];    /* the segment of the half that goes first */
} ray_wait;
typedef struct {
    uint32_t self, frame;
    void (*lifted)(void);
    struct recomp_cpu *cpu;
    int direct;                                     /* leaves are triangles of a mesh: 1 done here, 0 by calls, -1 not known yet */
    int dry;                                        /* verify: 1 no guest code may run, 2 it would have been needed */
    ss_mesh_ray mesh;
} ray_run;

/* t * b + (1 - t) * a: both products are exact in double */
static inline __attribute__((always_inline)) float32x4_t ray_mix(float32x4_t a, float32x4_t b, float t) {
    double dt = t, ds = 1.0f - t;
    float64x2_t l = vaddq_f64(vmulq_n_f64(vcvt_f64_f32(vget_low_f32(b)), dt), vmulq_n_f64(vcvt_f64_f32(vget_low_f32(a)), ds));
    float64x2_t h = vaddq_f64(vmulq_n_f64(vcvt_high_f64_f32(b), dt), vmulq_n_f64(vcvt_high_f64_f32(a), ds));
    return vcvt_high_f32_f64(vcvt_f32_f64(l), h);
}
/* 1 and the cut position if the plane lies between the ends */
static inline __attribute__((always_inline)) int ray_cut(float u0, float u1, float *t) {
    double d0 = u0, d1 = u1;
    if (!(d0 * d1 < 0.0)) return 0;
    *t = (float)(d0 / (d0 - d1));
    return 1;
}

static void call_guest(struct recomp_cpu *cpu, uint32_t va, uint32_t sp) {
    MEM32(sp - 4) = RECOMP_RETADDR;
    cpu->c_esp = sp - 4;
    recomp_func_t fn = void_resolve(va);
    fn();
}

/* The original's triangle test 0x005FFBC0 writes Havok's timer stream while that has room: such rays keep the calls. */
static int ray_timed(const ray_run *r, uint32_t e) {
    MEM32(e - 4) = MEM32(0x00D6DDC0u);
    call_guest(r->cpu, MEM32(0x00B9B16Cu), e - 4); /* TlsGetValue */
    return MEM32(r->cpu->c_eax + 4) < MEM32(r->cpu->c_eax + 12);
}

static __attribute__((noinline)) void ray_leaf(ray_run *r, uint32_t id, uint32_t chunk, uint32_t depth) {
    struct recomp_cpu *cpu = r->cpu;
    uint32_t self = r->self, e = r->frame - 0x300u * depth; /* esp of the original at this depth */
    uint32_t key = (MEM32(self + 0x68) & chunk << 8) | id, container = MEM32(self + 0x64);
    if (r->direct < 0) {
        r->direct = !ray_timed(r, e) && ss_native_mesh_ray_open(&r->mesh, self);
        if (r->direct && (int32_t)key >= 0) { ss_native_mesh_ray(&r->mesh, key); return; }
    }
    if (r->dry) { r->dry = 2; return; }
    MEM32(e - 4) = e + 0xE0; MEM32(e - 8) = key;
    cpu->c_ecx = container;
    call_guest(cpu, MEM32(MEM32(container) + 0x14), e - 8);
    uint32_t shape = cpu->c_eax, filter = MEM32(self + 0x44);
    if (filter) {
        MEM32(e - 4) = key; MEM32(e - 8) = MEM32(self + 0x64); MEM32(e - 12) = shape;
        MEM32(e - 16) = self + 0x20; MEM32(e - 20) = e + 0x2F;
        cpu->c_ecx = filter;
        call_guest(cpu, MEM32(MEM32(filter)), e - 20);
        if (!MEM8(cpu->c_eax)) return;
    }
    uint32_t output = MEM32(self + 0x58);
    if (output) {
        MEM32(output + 0x40) += 1;
        MEM32(e - 4) = MEM32(self + 0x58); MEM32(e - 8) = self + 0x20; MEM32(e - 12) = e + 0x2F;
        cpu->c_ecx = shape;
        call_guest(cpu, MEM32(MEM32(shape) + 0x20), e - 12);
        output = MEM32(self + 0x58);
        MEM32(output + 0x40) -= 1;
        uint8_t hit = MEM8(e + 0x2F);
        if (!hit) return;
        MEM8(self + 0x50) = hit;
        output = MEM32(self + 0x58);
        MEM32(self + 0x54) = MEM32(output + 0x10);
        MEM32(output + 4u * MEM32(output + 0x40) + 0x20) = key;
        return;
    }
    uint32_t body = MEM32(self + 0x60);
    MEM32(e + 0x7C) = body;
    MEM32(e + 0x78) = MEM32(body + 8);
    MEM32(e + 0x70) = shape; MEM32(e + 0x74) = key;
    MEM32(e - 4) = MEM32(self + 0x5C); MEM32(e - 8) = e + 0x70; MEM32(e - 12) = self + 0x20;
    cpu->c_ecx = shape;
    call_guest(cpu, MEM32(MEM32(shape) + 0x10), e - 12);
    MEM32(self + 0x54) = MEM32(MEM32(self + 0x5C) + 4);
}

static __attribute__((noinline, cold)) void ray_odd(ray_run *r, const uint8_t *pc, float *seg, const ray_space *q,
                                                    uint32_t prim, uint32_t chunk, uint32_t depth) {
    uint32_t e = r->frame - 0x300u * depth - 0x40u;
    if (r->dry) { r->dry = 2; return; }
    memcpy(HOST(e), q, sizeof *q); MEM32(e + 0x18) = prim; MEM32(e + 0x1C) = 0;
    memcpy(HOST(e + 0x20), seg, 32);
    MEM32(e - 4) = chunk; MEM32(e - 8) = e + 0x20; MEM32(e - 12) = GUEST(pc); MEM32(e - 16) = e; MEM32(e - 20) = RECOMP_RETADDR;
    r->cpu->c_ecx = r->self; r->cpu->c_esp = e - 20;
    r->lifted();
    memcpy(seg, HOST(e + 0x20), 32);
}

static void ray_walk(ray_run *r, const uint8_t *pc, float *seg, const ray_space *q, uint32_t prim, uint32_t chunk,
                     uint32_t depth) {
    ray_wait wait[DEPTH + 1], *w;
    ray_space own[SPACES];
    const uint32_t self = r->self;
    uint32_t n = 0, spaces = 0;
    for (;;) {
        uint32_t op = pc[0], axis = 999, left = 0, right;
        float a, b, hi, lo; /* both ends on the axis; the left half ends at hi, the right one starts at lo */
        int32_t c1, c2;
        switch (op) {
        case 0x10: case 0x11: case 0x12:
            axis = op - 0x10; a = seg[axis]; b = seg[axis + 4]; c1 = pc[1]; c2 = pc[2];
            goto split;
        case 0x13: a = seg[2] + seg[1]; b = seg[6] + seg[5]; goto twice;
        case 0x14: a = seg[1] - seg[2]; b = seg[5] - seg[6]; goto twice_less;
        case 0x15: a = seg[2] + seg[0]; b = seg[6] + seg[4]; goto twice;
        case 0x16: a = seg[0] - seg[2]; b = seg[4] - seg[6]; goto twice_less;
        case 0x17: a = seg[1] + seg[0]; b = seg[5] + seg[4]; goto twice;
        case 0x18: a = seg[0] - seg[1]; b = seg[4] - seg[5]; goto twice_less;
        case 0x19:
            a = (float)((double)seg[1] + seg[0] + seg[2]); b = (float)((double)seg[5] + seg[4] + seg[6]);
            c1 = 3 * pc[1]; c2 = 3 * pc[2];
            goto split;
        case 0x1A:
            a = (float)((double)seg[1] + seg[0] - seg[2]); b = (float)((double)seg[5] + seg[4] - seg[6]);
            c1 = 3 * (pc[1] - 0x55); c2 = 3 * (pc[2] - 0x55);
            goto split;
        case 0x1B:
            a = (float)((double)seg[0] - seg[1] + seg[2]); b = (float)((double)seg[4] - seg[5] + seg[6]);
            c1 = 3 * (pc[1] - 0x55); c2 = 3 * (pc[2] - 0x55);
            goto split;
        case 0x1C:
            a = (float)((double)seg[0] - seg[1] - seg[2]); b = (float)((double)seg[4] - seg[5] - seg[6]);
            c1 = 3 * (pc[1] - 0xAA); c2 = 3 * (pc[2] - 0xAA);
            goto split;
        twice: c1 = 2 * pc[1]; c2 = 2 * pc[2]; goto split;
        twice_less: c1 = 2 * pc[1] - 0xFF; c2 = 2 * pc[2] - 0xFF;
        split:
            hi = (float)c1; lo = (float)c2; right = pc[3]; pc += 4;
            break;
        case 0x20: case 0x21: case 0x22:
            axis = op - 0x20; a = seg[axis]; b = seg[axis + 4];
            lo = (float)pc[1]; hi = 1.0f + lo; right = pc[2]; pc += 3;
            break;
        case 0x23: case 0x24: case 0x25:
            axis = op - 0x23; a = seg[axis]; b = seg[axis + 4];
            hi = (float)pc[1]; lo = (float)pc[2]; left = BE16(pc + 3); right = BE16(pc + 5); pc += 7;
            break;
        case 0x29: case 0x2A: case 0x2B: {
            float unit = MEMF(self + 0x14);
            axis = op - 0x29;
            lo = (float)(int32_t)BE24(pc + 1) * unit * q->scale - q->off[axis];
            hi = (float)(int32_t)BE24(pc + 4) * unit * q->scale - q->off[axis];
            pc += 7;
            goto slab;
        }
        case 0x26: case 0x27: case 0x28:
            axis = op - 0x26; lo = (float)pc[1]; hi = (float)pc[2]; pc += 3;
        slab: {
            float t;
            a = seg[axis]; b = seg[axis + 4];
            unsigned down = !(b > a); /* the end that leaves through hi: 0 to, 1 from */
            if (down ? lo > a || hi < b : lo > b || hi < a) goto done;
            float32x4_t from = vld1q_f32(seg), to = vld1q_f32(seg + 4);
            if (ray_cut(a - hi, b - hi, &t)) vst1q_f32(down ? seg : seg + 4, ray_mix(from, to, t));
            if (ray_cut(a - lo, b - lo, &t)) vst1q_f32(down ? seg + 4 : seg, ray_mix(from, to, t));
            continue;
        }
        case 0x05: pc += 2 + pc[1]; continue;
        case 0x06: pc += 3 + BE16(pc + 1); continue;
        case 0x07: pc += 4 + BE24(pc + 1); continue;
        case 0x0C:
            chunk = BE16(pc + 1);
            pc = HOST(MEM32(MEM32(self + 0x10) + 0x20) + (chunk << 9));
            continue;
        case 0x01: case 0x02: case 0x03: case 0x04: {
            if (UNLIKELY(spaces == SPACES)) { ray_walk(r, pc, seg, q, prim, chunk, depth + n); goto done; }
            ray_space *to = &own[spaces++];
            float32x4_t c = vcvtq_f32_s32(code_bytes(pc));
            float scale = (float)(1u << op);
            vst1q_f32(seg, vmulq_n_f32(vsubq_f32(vld1q_f32(seg), c), scale));
            vst1q_f32(seg + 4, vmulq_n_f32(vsubq_f32(vld1q_f32(seg + 4), c), scale));
            vst1q_f32(to->off, vmulq_n_f32(vaddq_f32(c, vld1q_f32(q->off)), scale));
            to->scale = scale * q->scale; to->shift = q->shift + op;
            q = to; pc += 4;
            continue;
        }
        case 0x09: prim += pc[1]; pc += 2; continue;
        case 0x0A: prim += BE16(pc + 1); pc += 3; continue;
        case 0x0B: prim = BE32(pc + 1); pc += 5; continue;
        case 0x0D: pc += 5; continue;
        case 0x60: case 0x61: case 0x62: case 0x63: pc += 2; continue; /* a property nobody reads */
        case 0x64: case 0x65: case 0x66: case 0x67: pc += 3; continue;
        case 0x68: case 0x69: case 0x6A: case 0x6B: pc += 5; continue;
        case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
        case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            right = op - 0x30; goto leaf;
        case 0x50: right = pc[1]; goto leaf;
        case 0x51: right = BE16(pc + 1); goto leaf;
        case 0x52: right = BE24(pc + 1); goto leaf;
        case 0x53: right = BE32(pc + 1);
        leaf: {
            uint32_t key = (r->mesh.mask & chunk << 8) | (prim + right);
            if (__builtin_expect(r->direct > 0 && (int32_t)key >= 0, 1)) ss_native_mesh_ray(&r->mesh, key);
            else ray_leaf(r, prim + right, chunk, depth + n);
            goto done;
        }
        case 0x00: goto done;
        default: ray_odd(r, pc, seg, q, prim, chunk, depth + n); goto done;
        }
        if (b < lo && a < lo) { pc += left; continue; }
        if (hi < a && hi < b) { pc += right; continue; }
        {   /* both halves: first the one the ray enters first, up to the far plane of that half */
            float t, x0 = a - hi, x1 = b - hi, y0 = a - lo, y1 = b - lo;
            float32x4_t from = vld1q_f32(seg), to = vld1q_f32(seg + 4);
            const uint8_t *first;
            w = &wait[n];
            w->axis = axis; w->seg = seg; w->q = q; w->prim = prim; w->chunk = chunk;
            if (x1 > x0) {
                first = pc + left; w->pc = pc + right; w->u0 = y0; w->u1 = y1; w->limit = lo; w->high = 0;
                if (ray_cut(x0, x1, &t)) to = ray_mix(from, to, t);
            } else {
                first = pc + right; w->pc = pc + left; w->u0 = x0; w->u1 = x1; w->limit = hi; w->high = 1;
                if (ray_cut(y0, y1, &t)) to = ray_mix(from, to, t);
            }
            vst1q_f32(w->near_, from); vst1q_f32(w->near_ + 4, to);
            if (UNLIKELY(n == DEPTH)) {
                ray_walk(r, first, w->near_, q, prim, chunk, depth + n + 1);
                goto second;
            }
            ++n; pc = first; seg = w->near_;
            continue;
        }
    done:
        if (!n) return;
        w = &wait[--n];
        prim = w->prim; chunk = w->chunk; seg = w->seg;
        if (q != w->q) {
            q = w->q;
            uintptr_t slot = (uintptr_t)q - (uintptr_t)own;
            spaces = slot < sizeof own ? (uint32_t)(slot / sizeof *own) + 1u : 0u;
        }
    second: {
            float t, part = MEMF(self + 0x54); /* hits found so far shorten the ray */
            pc = w->pc;
            if (ray_cut(w->u0, w->u1, &t)) vst1q_f32(seg, ray_mix(vld1q_f32(seg), vld1q_f32(seg + 4), t));
            if (1.0f > part) {
                float32x4_t to = ray_mix(vld1q_f32((const float *)HOST(self + 0x20)), vld1q_f32((const float *)HOST(self + 0x30)), part);
                to = vsubq_f32(to, vld1q_f32((const float *)HOST(MEM32(self + 0x10) + 0x10)));
                to = vsubq_f32(vmulq_n_f32(to, q->scale), vld1q_f32(q->off));
                vst1q_f32(seg + 4, to);
                if (w->axis < 3 && (w->high ? w->limit < seg[4 + w->axis] : w->limit > seg[4 + w->axis])) goto done;
            }
        }
    }
}

/* Finite inputs: then every NaN is the default one and the order of an addition's operands has no effect. */
static inline int finite4(uint32_t va) {
    return vmaxvq_u32(vandq_u32(vld1q_u32((const uint32_t *)HOST(va)), vdupq_n_u32(0x7FFFFFFFu))) < 0x7F800000u;
}

/* native-lib-verify=1: the native walk first, without guest calls; what it wrote is taken back and the lifted code decides. */
static __attribute__((noinline, cold)) void ray_verify(ray_run *r, uint32_t sp) {
    uint32_t self = r->self, out = MEM32(self + 0x58), arg[5], was[29], own[29], seg[8];
    float line[8] __attribute__((aligned(16)));
    if (!out) { r->lifted(); return; }
    memcpy(arg, HOST(sp), sizeof arg); memcpy(seg, HOST(arg[3]), sizeof seg); memcpy(line, seg, sizeof line);
    memcpy(was, HOST(self + 0x50), 12); memcpy(was + 3, HOST(out), 0x68);
    r->dry = 1;
    ray_walk(r, HOST(arg[2]), line, (const ray_space *)HOST(arg[1]), MEM32(arg[1] + 0x18), arg[4], 0);
    memcpy(own, HOST(self + 0x50), 12); memcpy(own + 3, HOST(out), 0x68);
    memcpy(HOST(self + 0x50), was, 12); memcpy(HOST(out), was + 3, 0x68);
    memcpy(HOST(sp), arg, sizeof arg);
    r->cpu->c_ecx = self; r->cpu->c_esp = sp;
    r->lifted();
    memcpy(was, HOST(self + 0x50), 12); memcpy(was + 3, HOST(out), 0x68);
    if (r->dry == 1) ss_native_kernel_verified(8, 0x006EB020u, !memcmp(was, own, sizeof was) && r->cpu->c_esp == sp + 20);
}

/* thiscall, arguments: query, code address, segment (changed in place), chunk */
void ss_native_mopp_ray(void (*lifted)(void)) {
    struct recomp_cpu *cpu = void_cpu();
    uint32_t sp = cpu->c_esp, self = cpu->c_ecx;
    if (!ss_native_kernel_mode() || !MEM8(0x00D6F401u)) { lifted(); return; }
    uint32_t query = MEM32(sp + 4), seg = MEM32(sp + 12);
    if (!finite4(seg) || !finite4(seg + 16) || !finite4(query) || (MEM32(query + 0x14) & 0x7FFFFFFFu) >= 0x7F800000u ||
        !finite4(self + 0x20) || !finite4(self + 0x30) || !finite4(MEM32(self + 0x10) + 0x10)) { lifted(); return; }
    ray_run r;
    r.self = self; r.frame = ((sp - 4) & ~15u) - 0x2E0u; r.lifted = lifted; r.cpu = cpu; r.direct = -1; r.dry = 0; r.mesh.mask = 0;
    if (UNLIKELY(ss_native_kernel_mode() == 2)) { ray_verify(&r, sp); return; }
    ray_walk(&r, HOST(MEM32(sp + 8)), (float *)HOST(seg), (const ray_space *)HOST(query), MEM32(query + 0x18), MEM32(sp + 16), 0);
    cpu->c_esp = sp + 20; /* eax, ecx, edx are scratch: no caller reads them */
}
