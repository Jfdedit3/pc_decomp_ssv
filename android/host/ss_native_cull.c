/* Native form of sub_0082BAF0: boxes (min xyzw, max xyzw; 0x20 bytes each)
 * against seven planes. For every box the largest signed distance goes into
 * min.w; the caller tests its sign. Same IEEE operations in the same order as
 * the SSE code: d = (y*b + w) + (x*a + z*c), then m = d > m ? d : m. */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"
#include <arm_neon.h>
#include <stdlib.h>

/* Returns 0 without any side effect when the inputs are outside the checked domain. */
int ss_native_cull(void) {
    uint32_t header = g_ecx;
    const uint8_t *h = (const uint8_t *)&MEM32(header);
    uint32_t box = MEM32(header), first = box;
    int32_t count = (int32_t)MEM32(header + 4);
    float floor_;
    uint32_t bits = MEM32(0x00C23D7Cu);
    __builtin_memcpy(&floor_, &bits, 4);
    if ((header | box) & 15u || floor_ != floor_ || floor_ == 0.0f ||
        MEM32(0x00D7E6DCu) != 0u || MEM32(0x00D36980u) != 0xFFFFFFFFu ||
        (count > 0 && (uint64_t)box + 32u * (uint64_t)count > UINT64_C(0x100000000)))
        return 0;
    if (count > 0) {
        /* planes 0-3 and 3-6 as columns; plane 3 twice does not change a maximum */
        float32x4x4_t pa = vld4q_f32((const float *)(h + 0x10)), pb = vld4q_f32((const float *)(h + 0x40));
        uint32x4x4_t ma = vld4q_u32((const uint32_t *)(h + 0x80)), mb = vld4q_u32((const uint32_t *)(h + 0xB0));
        float32x4_t lowest = vdupq_n_f32(floor_);
        uint8_t *p = (uint8_t *)&MEM32(box), *end = p + 32u * (uint32_t)count;
        do {
            float32x4_t lo = vld1q_f32((const float *)p), hi = vld1q_f32((const float *)(p + 16));
            __builtin_prefetch(p + 0x400);
#define COL(m, i, l) vbslq_f32((m).val[i], vdupq_laneq_f32(hi, l), vdupq_laneq_f32(lo, l))
#define DIST(pl, m) vaddq_f32( \
                vaddq_f32(vmulq_f32(COL(m, 1, 1), (pl).val[1]), vmulq_f32(COL(m, 3, 3), (pl).val[3])), \
                vaddq_f32(vmulq_f32(COL(m, 0, 0), (pl).val[0]), vmulq_f32(COL(m, 2, 2), (pl).val[2])))
            float32x4_t da = DIST(pa, ma), db = DIST(pb, mb);
            /* maxnm skips NaN distances exactly as "d > m ? d : m" does */
            float m = vmaxnmvq_f32(vmaxnmq_f32(vmaxnmq_f32(da, db), lowest));
            if (__builtin_expect(m == 0.0f, 0)) { /* +0 against -0: the first one in plane order stays */
                float d[8]; vst1q_f32(d, da); vst1q_f32(d + 4, db);
                m = floor_;
                for (int i = 0; i < 8; ++i) if (d[i] > m) m = d[i];
            }
            *(float *)(p + 12) = m;
            p += 32;
        } while (p != end);
    }
    g_eax = first + (count > 0 ? 32u * (uint32_t)count : 0u);
    g_edx = (uint32_t)count;
    if (count > 0) g_ecx = 0;
    g_esp += 4;
    return 1;
}

extern int ss_native_kernel_mode(void);
extern void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal);

/* mode 0 lifted, 1 native, 2 verify (the lifted result stays authoritative) */
void ss_native_cull_dispatch(void (*lifted)(void)) {
    static int reported;
    int mode = ss_native_kernel_mode();
    if (mode == 1 && ss_native_cull()) return;
    if (mode != 2) { lifted(); return; }
    uint32_t header = g_ecx, box = MEM32(header), sp0 = g_esp, a0 = g_eax, d0 = g_edx;
    int32_t count = (int32_t)MEM32(header + 4);
    uint32_t *w = count > 0 ? malloc(8u * (size_t)count) : NULL;
    if (!w) { lifted(); return; }
    for (int32_t i = 0; i < count; ++i) w[i] = MEM32(box + 32u * (uint32_t)i + 12);
    int ran = ss_native_cull();
    for (int32_t i = 0; ran && i < count; ++i) {
        w[count + i] = MEM32(box + 32u * (uint32_t)i + 12);
        MEM32(box + 32u * (uint32_t)i + 12) = w[i];
    }
    g_ecx = header; g_esp = sp0; g_eax = a0; g_edx = d0;
    lifted();
    if (!ran) { free(w); return; }
    int32_t i = 0;
    for (; i < count; ++i)
        if (MEM32(box + 32u * (uint32_t)i + 12) != w[count + i]) {
            if (!__atomic_exchange_n(&reported, 1, __ATOMIC_RELAXED))
                void_log("[native-lib] MISMATCH 0082baf0 box=%d of %d native=%08x lifted=%08x", (int)i, (int)count,
                         w[count + i], MEM32(box + 32u * (uint32_t)i + 12));
            break;
        }
    ss_native_kernel_verified(0, 0x0082BAF0u, i == count && g_eax == box + 32u * (uint32_t)count &&
                              g_ecx == 0u && g_edx == (uint32_t)count && g_esp == sp0 + 4u);
    free(w);
}
