/* Native inner loop of the LZSS stream decoder sub_005747B0 (4 KB window at
 * +0x1E0, 1 KB input block at +0x11F1). Called at the loop head 0x0057487E; it
 * decodes whole items and leaves every register, stack slot and state field
 * as the lifted loop has them there. Block refills, the item that reaches the
 * output limit, and resumed matches stay in the lifted code. */
#include <stdint.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif
#ifdef SS_NATIVE_LZSS_TEST
#define memcpy __builtin_memcpy     /* a test build without a C library */
#else
#include <string.h>
#endif

#ifndef SS_LZSS_SEGMENTS
#define SS_LZSS_SEGMENTS 1      /* 0: item by item only */
#endif

typedef struct {
    uint8_t *w;                 /* 4096-byte window; the object goes on with 17 unused bytes and the input block */
    const uint8_t *src;         /* 1 KB input block */
    uint8_t *dst;
    uint32_t in, win, flags, room;
    uint32_t match;             /* last match token (offset, length - 3) or LZ_NONE */
} lz_state;
#define LZ_NONE 0xFFFFFFFFu
#define LZ_AT(t) (((t) & 0xFFu) | ((t) >> 12 << 8))
#define LZ_LEN(t) (((t) >> 8 & 15u) + 3u)

static inline __attribute__((always_inline)) uint32_t lz_token(const uint8_t *p) { uint16_t t; memcpy(&t, p, 2); return t; }

#if SS_LZSS_SEGMENTS
#define LZ_KEEP(x) __asm__("" : "+r"(x))
/* LZ_AT(t); the compiler makes four instructions of it */
static inline __attribute__((always_inline)) uint64_t lz_at(uint64_t t)
{
#ifdef __aarch64__
    __asm__("bfi %0, %1, #8, #56" : "+r"(t) : "r"(t >> 12));
    return t;
#else
    return LZ_AT(t);
#endif
}
enum {
    LZ_SEG = 1024, LZ_EXT = 17,
    LZ_TAIL = 18,       /* the widest store goes this far behind its start */
    LZ_BACK = 40,       /* `old` is used up to 33 bytes behind the end */
    LZ_LAST_GROUP = 1006 /* a flag group that starts here has its last item at 0x3FD or before; the 8-byte loads end at +0x15F8, the end of the object */
};

static inline __attribute__((always_inline)) void lz_copy(uint8_t *restrict d, const uint8_t *restrict s, uint32_t n)
{
    if (n < 32u) { while (n--) { *d++ = *s++; __asm__ volatile("" : : : ); } return; }
    const uint8_t *e = s + n - 32;
    do { memcpy(d, s, 32); d += 32; s += 32; } while (s < e);
    memcpy(d - (s - e), e, 32);
}

/* 16 bytes at q that repeat the `back` bytes before q; back is 1 to 15 */
static inline __attribute__((always_inline)) void lz_repeat(uint8_t *q, uint32_t back)
{
#define R4(d, k) (k) % (d), ((k) + 1) % (d), ((k) + 2) % (d), ((k) + 3) % (d)
#define R16(d) { R4(d, 0), R4(d, 4), R4(d, 8), R4(d, 12) }
    static const uint8_t order[15][16] __attribute__((aligned(16))) = { R16(1), R16(2), R16(3), R16(4), R16(5), R16(6), R16(7), R16(8),
        R16(9), R16(10), R16(11), R16(12), R16(13), R16(14), R16(15) };
#ifdef __aarch64__
    vst1q_u8(q, vqtbl1q_u8(vld1q_u8(q - back), vld1q_u8(order[back - 1])));
#else
    for (uint32_t k = 0; k < 16u; ++k) { q[k] = q[(int32_t)order[back - 1][k] - (int32_t)back]; LZ_KEEP(q); }
#endif
}

/* The matches a copy of 18 bytes gets wrong: fed by themselves, or read from the 15 bytes behind the write
 * position, which an earlier wide store may have damaged (`old` has them as they were). */
static __attribute__((noinline)) void lz_rare(uint8_t *w, const uint8_t *old, uint32_t win, uint32_t c, uint32_t at, uint32_t n)
{
    if (at - c < 34u) for (uint32_t k = 0; k < n; ++k) ((volatile uint8_t *)w)[c + k] = at + k < 4096u ? old[at + k - win] : w[at + k];
    else {                      /* fed by itself: the first `back` bytes again and again, back < n <= 18 */
        uint32_t back = c - at;
        uint8_t *q = w + c;
        if (back < 16u) lz_repeat(q, back); else memcpy(q, w + at, 16);
        q[16] = q[16 - (int32_t)back]; LZ_KEEP(q); q[17] = q[17 - (int32_t)back];
    }
}

/* Whole flag groups straight in the window, with 8- and 16-byte stores that may run past the item. What they damage
 * is the oldest history: it is put back at the end. The output buffer gets its exact bytes in one copy. `f` is the
 * flag word after its shift; without bit 8 the next item starts a group. Stops at the item that does not fit, like the
 * item loop. Returns the bytes made; 0: nothing changed. */
static inline __attribute__((always_inline)) uint32_t lz_segment(lz_state *z, uint32_t f)
{
    uint8_t *const w = z->w, *const start = w + z->win, *q = start, old[LZ_SEG + 128], ext[LZ_EXT];
    const uint8_t *s = z->src + z->in, *const last_group = z->src + LZ_LAST_GROUP, *match = 0;
    uint32_t win = z->win, end = win + (z->room < LZ_SEG ? z->room : LZ_SEG) - 1u, before = 0, bits, undone = 0;
    if (end > 4096u - LZ_TAIL) end = 4096u - LZ_TAIL;
    if (f & 0x100u) {
        uint32_t left = 24u - (uint32_t)__builtin_clz(f);    /* (byte | 0xFF00) >> k: 8 - k flags left */
        if (left > 7u || f >> left != 0xFFu) return 0;
        bits = ((f ^ 0xFFu) & ((1u << left) - 1u)) | 1u << left;
        f <<= 8u - left;
    } else {
        f = *s++; bits = f ^ 0x1FFu;
    }
    uint8_t *const stop = w + end;
    for (uint32_t k = 0, n = end + LZ_BACK - win; k < n; k += 64) memcpy(old + k, start + k, 64);
    memcpy(ext, w + 4096, LZ_EXT); memcpy(w + 4096, w, LZ_EXT);     /* a source may run over the window's end */
    /* bits from the top: 1 = match, 0 = literal, a 1 behind the last flag, then 0 */
    bits = __builtin_bitreverse32(bits);
    for (;;) {
        uint64_t r = (uint32_t)__builtin_clz(bits);
        LZ_KEEP(s);         /* pointers, not offsets from a base */
        memcpy(q, s, 8); s += r; q += r; bits <<= r; bits += bits;
        LZ_KEEP(s);
        if (!bits) {
            if (q >= stop || s > last_group) break;
            before = f; f = *s++; bits = __builtin_bitreverse32(f ^ 0x1FFu);
            continue;
        }
        uint16_t token; memcpy(&token, s, 2);
        uint64_t t = token, more = t >> 8 & 15u;        /* length - 3 */
        uint8_t *next = q + more;
        if (next > stop - 3) { undone = 1; break; }
        s += 2;
        const uint8_t *from3 = w + 3 + lz_at(t);
        if (__builtin_expect((uint64_t)(q - from3) - more >= (uint64_t)-33, 0)) lz_rare(w, old, win, (uint32_t)(q - w), (uint32_t)(from3 - 3 - w), (uint32_t)more + 3u);
        else { uint16_t tail; uint8_t body[16]; memcpy(body, from3 - 3, 16); memcpy(&tail, from3 + 13, 2); memcpy(q, body, 16); memcpy(q + 16, &tail, 2); }
        match = s; q = next + 3;
    }
    uint32_t over = q > stop ? (uint32_t)(q - stop) : 0;    /* literals that do not fit */
    q -= over; s -= over;
    if (bits) undone += 31u - (uint32_t)__builtin_ctz(bits);
    uint32_t used = 8u - undone - over, made = (uint32_t)(q - start);   /* items done of this group */
    memcpy(q, old + made, LZ_TAIL); memcpy(w + 4096, ext, LZ_EXT);
    if (!made) return 0;
    if (!used) { --s; f = before; used = 8; }   /* not one: as if its flags were not read */
    z->flags = (f | 0xFF00u) >> (used - 1u);
    lz_copy(z->dst, start, made);
    z->dst += made; z->room -= made; z->in = (uint32_t)(s - z->src); z->win = win + made;
    if (match) z->match = lz_token(match - 2);
    return made;
}
#endif

static inline __attribute__((always_inline)) void lz_items(lz_state *z)
{
    while (z->in <= 0x3FDu) {
        uint32_t f = (uint32_t)((int32_t)z->flags >> 1), i = z->in, win = z->win;
        uint8_t *restrict w = z->w; uint8_t *restrict dst = z->dst;
#if SS_LZSS_SEGMENTS
        if (z->room > 20u && win > LZ_EXT && win <= 4096u - 2u * LZ_TAIL && i <= LZ_LAST_GROUP && lz_segment(z, f)) continue;
#endif
        if (!(f & 0x100u)) f = z->src[i++] | 0xFF00u;
        if (f & 1u) {
            if (z->room <= 1u) break;
            w[win] = *dst = z->src[i];
            z->dst = dst + 1; z->win = (win + 1u) & 0xFFFu; z->in = i + 1u; z->flags = f; --z->room;
            continue;
        }
        uint32_t t = lz_token(z->src + i), at = LZ_AT(t), n = LZ_LEN(t);
        if (z->room <= n) break;
        for (uint32_t k = 0; k < n; ++k) {
            uint8_t c = w[(at + k) & 0xFFFu];
            w[(win + k) & 0xFFFu] = c; dst[k] = c;
        }
        z->dst = dst + n; z->room -= n; z->win = (win + n) & 0xFFFu; z->in = i + 2u; z->flags = f; z->match = t;
    }
}

#ifdef SS_NATIVE_LZSS_TEST
__attribute__((visibility("default"))) void lz_test(lz_state *z) { lz_items(z); }
#else
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"

extern int ss_native_kernel_mode(void);

void ss_native_lzss(void) {
    if (ss_native_kernel_mode() != 1) return;
    uint32_t self = g_esi, frame = g_esp, in = g_edi, win = g_ebp, out = g_eax, done = g_ecx;
    uint32_t limit = MEM32(frame + 0x38), flags = MEM32(frame + 0x34);
    if (in > 0x3FDu || win > 0xFFFu || MEM32(self + 0x1C4) == 2u ||
        (int32_t)done < 0 || (int32_t)limit <= (int32_t)done || self > 0xFFFFE000u ||
        out > 0xFFFFFFFFu - (limit - done) ||
        (out < self + 0x1600u && out + (limit - done) > self) ||
        (frame < self + 0x1600u && frame + 0x40u > self) ||
        (out < frame + 0x40u && out + (limit - done) > frame)) return;
    lz_state z = { (uint8_t *)&MEM32(self) + 0x1E0, (const uint8_t *)&MEM32(self) + 0x11F1, (uint8_t *)&MEM8(out),
                   in, win, flags, limit - done, LZ_NONE };
    lz_items(&z);
    if (z.in == in) return;
    uint32_t made = limit - done - z.room;
    g_eax = out + made; g_ecx = done + made; g_edi = z.in; g_ebp = z.win; g_ebx = z.w[(z.win - 1u) & 0xFFFu];
    MEM32(frame + 0x34) = z.flags; MEM32(frame + 0x14) = g_eax; MEM32(frame + 0x10) = done + made;
    if (z.match != LZ_NONE) {
        uint32_t n = LZ_LEN(z.match);
        MEM32(frame + 0x1C) = LZ_AT(z.match); MEM32(frame + 0x20) = n - 1u; MEM32(frame + 0x18) = n;
    }
}
#endif
