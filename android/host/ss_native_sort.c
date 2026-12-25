/* Native forms of three Havok quicksorts (cdecl: base, lo, hi, unused). Same
 * pivot choice, scan and swap order as the originals, so equal keys end up in
 * the same places. 0x006EA260: 8-byte pairs by (u32 at +0, u32 at +4);
 * 0x006EA080: 32-byte records by the u32 at +0; 0x0060C6B0: plain u32. */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"
#include <stdlib.h>
#include <string.h>

#define QSORT(name, T, KEY)                                                   \
static int32_t name(T *restrict a, int32_t lo, int32_t hi) {                  \
    for (;;) {                                                                \
        int32_t i = lo, j = hi;                                               \
        const T mid = a[(int32_t)((uint32_t)lo + (uint32_t)hi) >> 1];         \
        const uint64_t k = KEY(mid);                                          \
        do {                                                                  \
            while (KEY(a[i]) < k) ++i;                                        \
            while (k < KEY(a[j])) --j;                                        \
            if (j < i) break;                                                 \
            if (j != i) { T t = a[j]; a[j] = a[i]; a[i] = t; }                \
            --j; ++i;                                                         \
        } while (i <= j);                                                     \
        if (lo < j) name(a, lo, j);                                           \
        if (i >= hi) return lo;                                               \
        lo = i;                                                               \
    }                                                                         \
}
typedef uint64_t __attribute__((aligned(4))) pair64;
typedef struct { uint32_t w[8]; } rec32;
#define KEY_PAIR(x) (((uint64_t)(x) << 32) | ((uint64_t)(x) >> 32))
#define KEY_REC(x) ((x).w[0])
#define KEY_U32(x) (x)
QSORT(sort_pairs, pair64, KEY_PAIR)
QSORT(sort_records, rec32, KEY_REC)
QSORT(sort_words, uint32_t, KEY_U32)

extern int ss_native_kernel_mode(void);
extern void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal);

/* Verify mode sorts a copy; the lifted result stays authoritative. */
#define ENTRY(fn, sort, T, kernel, va)                                        \
void fn(void (*lifted)(void)) {                                               \
    uint32_t sp = g_esp, base = MEM32(sp + 4);                                \
    int32_t lo = (int32_t)MEM32(sp + 8), hi = (int32_t)MEM32(sp + 12);        \
    int mode = ss_native_kernel_mode();                                       \
    if (!mode || (base & 3u)) { lifted(); return; }                           \
    T *a = (T *)(uintptr_t)&MEM32(base);                                      \
    if (mode == 1) {                                                          \
        MEM32(sp + 8) = (uint32_t)sort(a, lo, hi);                            \
        g_esp = sp + 4; /* eax, ecx, edx are scratch: no caller reads them */ \
        return;                                                               \
    }                                                                         \
    size_t bytes = lo <= hi ? ((size_t)(hi - lo) + 1u) * sizeof(T) : 0u;      \
    T *copy = bytes ? malloc(bytes) : NULL;                                   \
    if (!copy) { lifted(); return; }                                          \
    memcpy(copy, a + lo, bytes);                                              \
    int32_t last = sort(copy, 0, hi - lo) + lo;                               \
    lifted();                                                                 \
    ss_native_kernel_verified(kernel, va, !memcmp(copy, a + lo, bytes) &&     \
                              (int32_t)MEM32(sp + 8) == last && g_esp == sp + 4u); \
    free(copy);                                                               \
}
ENTRY(ss_native_sort_pairs, sort_pairs, pair64, 1, 0x006EA260u)
ENTRY(ss_native_sort_records, sort_records, rec32, 2, 0x006EA080u)
ENTRY(ss_native_sort_words, sort_words, uint32_t, 3, 0x0060C6B0u)
