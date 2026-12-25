/* Native forms of the points of a track spline node: 0x00501240 turns a vector by a quaternion, 0x00A1DA20 and 0x00A1DAB0 give
 * the two edges of the track at a node, 0x00A1DE60 a point between them. A node: quaternion, position at 0x10, width at 0x40,
 * place across the track at [0x48] + 0xC. The originals turn the same vector by the same quaternion once per edge.
 * Every step is a float operation in the order of the original, so the results have the same bits. ecx, edx, the SSE
 * registers and the stack below esp are scratch: no caller reads them after the call. */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"
#include <arm_neon.h>
#include <string.h>

extern int ss_native_kernel_mode(void);
extern void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal);

#define HOST(va) ((uint8_t *)(uintptr_t)&MEM8(va))
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define SIDE 0x00D1B680u                            /* the vector across the track in the node's frame */

static inline float32x4_t load3(uint32_t va) {
    const float *p = (const float *)HOST(va);
    return vld1q_lane_f32(p + 2, vcombine_f32(vld1_f32(p), vdup_n_f32(0.0f)), 2);
}
static inline void store3(float *p, float32x4_t v) { vst1_f32(p, vget_low_f32(v)); vst1q_lane_f32(p + 2, v, 2); }
static inline float32x4_t yzx(float32x4_t v) { /* the last word is of no use */
    return vextq_f32(vextq_f32(v, v, 3), v, 2);
}
/* 0x005010E0, the product of two quaternions: b * a.w + a * b.w + cross(a, b); a.w * b.w - (a.x * b.x + a.z * b.z + a.y * b.y) */
static inline __attribute__((always_inline)) float32x4_t product(float32x4_t a, float32x4_t a_yzx, float32x4_t b, float32x4_t b_yzx) {
    float32x4_t cross = yzx(vsubq_f32(vmulq_f32(a, b_yzx), vmulq_f32(a_yzx, b)));
    return vaddq_f32(vaddq_f32(vmulq_laneq_f32(b, a, 3), vmulq_laneq_f32(a, b, 3)), cross);
}
static inline __attribute__((always_inline)) float32x4_t turn(float32x4_t q, float32x4_t v) {
    float32x4_t q_yzx = yzx(q), m = vmulq_f32(q, v), back = vsubq_f32(vdupq_n_f32(-0.0f), q);
    float32x4_t half = product(q, q_yzx, v, yzx(v));
    float w = vgetq_lane_f32(q, 3) * 0.0f - (vgetq_lane_f32(m, 0) + vgetq_lane_f32(m, 2) + vgetq_lane_f32(m, 1));
    half = vsetq_lane_f32(w, half, 3); back = vcopyq_laneq_f32(back, 3, q, 3);
    return product(half, yzx(half), back, vsubq_f32(vdupq_n_f32(-0.0f), q_yzx));
}
/* half the width along the turned vector */
static inline __attribute__((always_inline)) float32x4_t reach(uint32_t node, float half) {
    return vmulq_n_f32(turn(vld1q_f32((const float *)HOST(node)), load3(SIDE)), MEMF(node + 0x40) * half);
}

/* The result goes to the guest; with native-lib-verify=1 it is only compared with that of the lifted code. */
static __attribute__((noinline, cold)) void verify(void (*lifted)(void), uint32_t va, uint32_t out, float32x4_t point, uint32_t end) {
    float own[3];
    store3(own, point);
    lifted();
    struct recomp_cpu *cpu = void_cpu();
    ss_native_kernel_verified(9, va, !memcmp(own, HOST(out), sizeof own) && cpu->c_eax == out && cpu->c_esp == end);
}
static inline __attribute__((always_inline)) void give(void (*lifted)(void), int mode, uint32_t va, uint32_t out, float32x4_t point, uint32_t end) {
    if (UNLIKELY(mode == 2)) { verify(lifted, va, out, point, end); return; }
    struct recomp_cpu *cpu = void_cpu();
    store3((float *)HOST(out), point);
    cpu->c_eax = out; cpu->c_esp = end;
}

/* cdecl: result, quaternion, vector */
void ss_native_turn(void (*lifted)(void)) {
    int mode = ss_native_kernel_mode();
    struct recomp_cpu *cpu = void_cpu();
    uint32_t sp = cpu->c_esp;
    if (UNLIKELY(!mode)) { lifted(); return; }
    give(lifted, mode, 0x00501240u, MEM32(sp + 4), turn(vld1q_f32((const float *)HOST(MEM32(sp + 8))), load3(MEM32(sp + 12))), sp + 4);
}

/* thiscall { ?, node }, argument: result */
void ss_native_track_edge(void (*lifted)(void)) { /* 0x00A1DA20 */
    int mode = ss_native_kernel_mode();
    struct recomp_cpu *cpu = void_cpu();
    uint32_t sp = cpu->c_esp, node = MEM32(cpu->c_ecx + 4);
    if (UNLIKELY(!mode)) { lifted(); return; }
    give(lifted, mode, 0x00A1DA20u, MEM32(sp + 4), vaddq_f32(reach(node, -0.5f), vld1q_f32((const float *)HOST(node + 0x10))), sp + 8);
}
void ss_native_track_edge2(void (*lifted)(void)) { /* 0x00A1DAB0 */
    int mode = ss_native_kernel_mode();
    struct recomp_cpu *cpu = void_cpu();
    uint32_t sp = cpu->c_esp, node = MEM32(cpu->c_ecx + 4);
    if (UNLIKELY(!mode)) { lifted(); return; }
    give(lifted, mode, 0x00A1DAB0u, MEM32(sp + 4), vaddq_f32(reach(node, 0.5f), vld1q_f32((const float *)HOST(node + 0x10))), sp + 8);
}
void ss_native_track_point(void (*lifted)(void)) { /* 0x00A1DE60 */
    int mode = ss_native_kernel_mode();
    struct recomp_cpu *cpu = void_cpu();
    uint32_t sp = cpu->c_esp, self = cpu->c_ecx, node = MEM32(self + 4), place = MEM32(node + 0x48);
    /* the second virtual function gives the place: 0x00AE9180 returns the pointer read here */
    if (UNLIKELY(!mode || (place && MEM32(MEM32(self) + 4) != 0x00AE9180u))) { lifted(); return; }
    float32x4_t point = vld1q_f32((const float *)HOST(node + 0x10));
    if (place) {
        float32x4_t far = reach(node, 0.5f), one = vaddq_f32(point, far), two = vsubq_f32(point, far);
        point = vaddq_f32(vmulq_n_f32(vsubq_f32(one, two), MEMF(place + 0xC)), two);
    }
    give(lifted, mode, 0x00A1DE60u, MEM32(sp + 4), point, sp + 8);
}
