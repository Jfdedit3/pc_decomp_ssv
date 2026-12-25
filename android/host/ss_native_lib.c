/* Checksum primitives for the Split/Second native library work. */
#include <stdint.h>
#include <stddef.h>

#if defined(__aarch64__) && defined(__ANDROID__)
#include <arm_acle.h>
#include <sys/auxv.h>
#include <asm/hwcap.h>
#endif

static uint32_t crc_table[8][256];
/* 0 = uninitialized, 1 = initializing, 2 = ready. */
static unsigned crc_table_state;

static void crc_table_init(void) {
    unsigned state = __atomic_load_n(&crc_table_state, __ATOMIC_ACQUIRE);
    if (state == 2) return;
    unsigned expected = 0;
    if (__atomic_compare_exchange_n(&crc_table_state, &expected, 1, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        for (unsigned i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (unsigned j = 0; j < 8; ++j)
                c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
            crc_table[0][i] = c;
        }
        for (unsigned k = 1; k < 8; ++k)
            for (unsigned i = 0; i < 256; ++i) {
                uint32_t c = crc_table[k - 1][i];
                crc_table[k][i] = (c >> 8) ^ crc_table[0][c & 255];
            }
        __atomic_store_n(&crc_table_state, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&crc_table_state, __ATOMIC_ACQUIRE) != 2) { }
    }
}

uint32_t ss_native_crc32_portable(uint32_t crc, const uint8_t *p, size_t n) {
    crc_table_init();
    while (n >= 8) {
        uint32_t x = crc ^ ((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                             ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
        crc = crc_table[7][x & 255] ^ crc_table[6][(x >> 8) & 255] ^
              crc_table[5][(x >> 16) & 255] ^ crc_table[4][x >> 24] ^
              crc_table[3][p[4]] ^ crc_table[2][p[5]] ^
              crc_table[1][p[6]] ^ crc_table[0][p[7]];
        p += 8;
        n -= 8;
    }
    while (n--) crc = (crc >> 8) ^ crc_table[0][(crc ^ *p++) & 255];
    return crc;
}

#if defined(__aarch64__) && defined(__ANDROID__)
__attribute__((target("+crc")))
static uint32_t crc32_hw(uint32_t crc, const uint8_t *p, size_t n) {
    while (n >= 8) {
        uint64_t word;
        __builtin_memcpy(&word, p, sizeof word);
        crc = __crc32d(crc, word);
        p += 8;
        n -= 8;
    }
    if (n >= 4) {
        uint32_t word;
        __builtin_memcpy(&word, p, sizeof word);
        crc = __crc32w(crc, word);
        p += 4;
        n -= 4;
    }
    while (n--) crc = __crc32b(crc, *p++);
    return crc;
}
#endif

int ss_native_crc32_has_hw(void) {
#if defined(__aarch64__) && defined(__ANDROID__)
    return (getauxval(AT_HWCAP) & HWCAP_CRC32) != 0;
#else
    return 0;
#endif
}

uint32_t ss_native_crc32_raw(uint32_t crc, const uint8_t *p, size_t n) {
#if defined(__aarch64__) && defined(__ANDROID__)
    if (ss_native_crc32_has_hw()) return crc32_hw(crc, p, n);
#endif
    return ss_native_crc32_portable(crc, p, n);
}

uint32_t ss_native_java_hash(const uint8_t *p, int fold) {
    uint32_t h = 0;
    while (*p) {
        unsigned c = *p++;
        if ((fold & 0xff) && c >= 'A' && c <= 'Z') c += 0x20;
        h = 31u * h + (uint32_t)(int32_t)(int8_t)c;
    }
    return h & 0x7fffffffu;
}

/* A byte passed by 005317C0 is zero-extended before 005314B0 sees it. */
unsigned ss_native_fold_byte(unsigned c) {
    c &= 255u;
    return ((c >= 0x41 && c <= 0x5a) ||
            (c >= 0xc0 && c <= 0xd6) || (c >= 0xd8 && c <= 0xde)) ? c + 32 : c;
}

uint32_t ss_native_crc32_folded(uint32_t crc, const uint8_t *p) {
    crc_table_init();
    while (*p) {
        unsigned b = ss_native_fold_byte(*p++);
        crc = (crc >> 8) ^ crc_table[0][(crc ^ b) & 255];
    }
    return crc;
}

uint32_t ss_native_crc32_step(uint32_t value) {
    for (unsigned i = 0; i < 8; ++i)
        value = (value >> 1) ^ (0xedb88320u & (0u - (value & 1u)));
    return value;
}

/* Version 1.2.3's one-byte fast path intentionally precedes the NULL check. */
uint32_t ss_native_adler123(uint32_t adler, const uint8_t *p, uint32_t n) {
    uint32_t a = adler & 65535u, b = adler >> 16;
    if (n == 1) {
        a += *p;
        if (a >= 65521u) a -= 65521u;
        b += a;
        if (b >= 65521u) b -= 65521u;
        return (b << 16) | a;
    }
    if (!p) return 1;
    if (n < 16) {
        while (n--) { a += *p++; b += a; }
        if (a >= 65521u) a -= 65521u;
        return ((b % 65521u) << 16) | a;
    }
    while (n) {
        uint32_t count = n < 5552u ? n : 5552u;
        n -= count;
        while (count--) { a += *p++; b += a; }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}

uint32_t ss_native_adler122(uint32_t adler, const uint8_t *p, uint32_t n) {
    uint32_t a = adler & 65535u, b = adler >> 16;
    if (!p) return 1;
    while (n) {
        uint32_t count = n < 5552u ? n : 5552u;
        n -= count;
        while (count--) { a += *p++; b += a; }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}

#ifndef SS_NATIVE_CORE_ONLY
#ifdef SS_NATIVE_GUEST_TEST
/* Host-test guest memory and register file; never compiled into Android. */
extern uint8_t *ss_test_memory;
extern uint32_t g_eax, g_ecx, g_esp;
#define GPTR(a) ((void *)(ss_test_memory + (uint32_t)(a)))
#define MEM32(a) (*(uint32_t *)GPTR(a))
#define ARG(i) MEM32(g_esp + 4u + 4u * (i))
extern void *malloc(size_t);
extern void free(void *);
extern void *memcpy(void *, const void *, size_t);
extern void *memmove(void *, const void *, size_t);
extern int memcmp(const void *, const void *, size_t);
extern size_t strlen(const char *);
extern char *getenv(const char *);
extern int strcmp(const char *, const char *);
static void void_log(const char *fmt, ...) { (void)fmt; }
struct timespec { long long tv_sec; long tv_nsec; };
#define CLOCK_MONOTONIC 1
static int clock_gettime(int clock, struct timespec *t) { (void)clock; t->tv_sec = 0; t->tv_nsec = 0; return 0; }
#else
#include "host.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#endif

/* Guest-call bridge. The lifted callback is authoritative in verify mode. */
static int native_mode;
/* The hand-written kernels of hot game functions (ss_native_cull.c, _sort.c, _lzss.c, _sampler.c, _mopp.c, _solver.c, _mesh.c):
 * 0 lifted, 1 native, 2 verify. native-kernels=0 switches off only them, native-lib=0 all. */
static int kernel_mode;
int ss_native_kernel_mode(void) { return kernel_mode; }
void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal) {
    static uint64_t calls[16], bad[16];
    uint64_t n = __atomic_add_fetch(&calls[kernel], 1, __ATOMIC_RELAXED);
    uint64_t m = __atomic_add_fetch(&bad[kernel], !equal, __ATOMIC_RELAXED);
    if (!(n & (n - 1)) || !(n & 0x3FFF) || (!equal && m == 1))
        void_log("[native-lib] verify %08x calls=%llu mismatches=%llu", va, (unsigned long long)n, (unsigned long long)m);
}
#ifdef SS_NATIVE_GUEST_TEST
void ss_native_test_mode(int mode) { native_mode = mode; }
#endif
static uint64_t native_counts[27];
static unsigned native_mismatch[27];
static uint64_t native_last_stats;
static const uint32_t native_addresses[] = {
    0x00531770, 0x00508680, 0x00acc0f0, 0x005317c0, 0x00412520,
    0x00412620, 0x00a37b20, 0x00670da0, 0x00670e10, 0x005e7730,
    0x0197770f, 0x019774c2, 0x005e5770, 0x019773a9, 0x00530610,
    0x007577b0, 0x00758aa0, 0x0153e120, 0x0153ee50,
    0x005de380, 0x005de320, 0x005de560, 0x005dfb60,
    0x0197591e, 0x019758d0, 0x01975ad5, 0x01976bf9
};

void ss_native_lib_init(void) {
    const char *enable = getenv("SS_NATIVE_LIB"), *verify = getenv("SS_NATIVE_LIB_VERIFY");
    const char *kernels = getenv("SS_NATIVE_KERNELS");
    native_mode = verify && !strcmp(verify, "1") ? 2 :
                  enable && !strcmp(enable, "0") ? 0 : 1;
    kernel_mode = kernels && !strcmp(kernels, "0") ? 0 : native_mode;
    void_log("[native-lib] mode=%s kernels=%d crc32hw=%d", native_mode == 2 ? "verify" :
             native_mode == 1 ? "native" : "lifted", kernel_mode, ss_native_crc32_has_hw());
}

static void native_stats(unsigned index) {
    if (__atomic_add_fetch(&native_counts[index], 1, __ATOMIC_RELAXED) & 1023) return; /* the clock costs more than a short copy */
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return;
    uint64_t now = (uint64_t)ts.tv_sec;
    uint64_t prev = __atomic_load_n(&native_last_stats, __ATOMIC_RELAXED);
    if (now < prev + 10 || !__atomic_compare_exchange_n(&native_last_stats, &prev, now, 0,
                                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    for (unsigned i = 0; i < sizeof native_addresses / sizeof native_addresses[0]; ++i)
        void_log("[native-lib] stats %08x calls=%llu", native_addresses[i],
                 (unsigned long long)__atomic_load_n(&native_counts[i], __ATOMIC_RELAXED));
}

static uint32_t crc_string(uint32_t state, uint32_t guest) {
    const uint8_t *p = GPTR(guest);
    return ss_native_crc32_raw(state, p, strlen((const char *)p));
}

/* A result describes either one 32-bit object write or a copy operation.
 * copy_snapshot is captured before calling the lifted oracle, including
 * overlapping copies; the native operation never mutates guest state in verify. */
void ss_native_lib_dispatch(uint32_t va, void (*lifted)(void)) {
    unsigned index;
    for (index = 0; index < sizeof native_addresses / sizeof native_addresses[0]; ++index)
        if (native_addresses[index] == va) break;
    if (index == sizeof native_addresses / sizeof native_addresses[0] || !native_mode) {
        lifted(); return;
    }
    native_stats(index);
#ifndef SS_NATIVE_GUEST_TEST
    if (index >= 19) {
        extern void ss_native_inflate_dispatch(uint32_t, void (*)(void), int);
        ss_native_inflate_dispatch(va, lifted, native_mode);
        return;
    }
#endif
    unsigned nargs = (va == 0x00412620) ? 0 :
        (va == 0x00531770) ? 4 :
        (va == 0x005317c0 || va == 0x00670da0 || va == 0x00530610) ? 2 :
        (va == 0x00412520 || va == 0x005e7730 || va == 0x0197770f ||
         va == 0x005e5770 || va == 0x019773a9 || va == 0x007577b0 ||
         va == 0x00758aa0 || va == 0x0153e120 || va == 0x0153ee50) ? 3 : 1;
    uint32_t a = nargs > 0 ? ARG(0) : 0, b = nargs > 1 ? ARG(1) : 0;
    uint32_t c = nargs > 2 ? ARG(2) : 0, d = nargs > 3 ? ARG(3) : 0;
    uint32_t incoming_eax = g_eax, object = g_ecx, result = 0, write_addr = 0, write_value = 0;
    uint32_t incoming_esp = g_esp;
    uint32_t copy_dst = 0, copy_src = 0, copy_len = 0, pop = 4;
    int writes = 0, copying = 0, fallback = 0;
    uint8_t *snapshot = NULL;
    switch (va) {
    case 0x00531770: {
        uint64_t len = (uint64_t)b | ((uint64_t)c << 32);
        if (len > UINT32_MAX || (uint64_t)a + len > UINT64_C(0x100000000)) { fallback = 1; break; }
        result = ss_native_crc32_raw(d, GPTR(a), (size_t)len); break;
    }
    case 0x00508680: case 0x00acc0f0:
        result = crc_string(0xffffffffu, a);
        if (va == 0x00acc0f0) pop = 8;
        break;
    case 0x005317c0: result = ss_native_crc32_folded(b, GPTR(a)); break;
    case 0x00412520: {
        if ((b & 255u) >= 128) { fallback = 1; break; }
        const uint8_t *p = GPTR(a), *q = p;
        while (*q != (b & 255u)) ++q;
        result = ss_native_crc32_raw(c, p, (size_t)(q - p)); break;
    }
    case 0x00412620:
        if (MEM32(object + 8)) { result = incoming_eax; break; }
        result = crc_string(0xdeafd00du, MEM32(object) ? MEM32(object) : MEM32(0x00d65b80));
        writes = 1; write_addr = object + 8; write_value = result; break;
    case 0x00a37b20:
        result = object; writes = 1; write_addr = object;
        write_value = crc_string(0xffffffffu, a); pop = 8; break;
    case 0x00670da0:
        result = b; writes = 1; write_addr = object + 8;
        if ((int32_t)b <= 0) write_value = MEM32(write_addr);
        else if ((uint64_t)a + b > UINT64_C(0x100000000)) { fallback = 1; break; }
        else write_value = ss_native_crc32_raw(MEM32(write_addr), GPTR(a), b);
        pop = 12; break;
    case 0x00670e10: result = ss_native_crc32_step(a); break;
    case 0x005e7730: case 0x0197770f:
        if (!b) { result = 0; break; }
        if ((uint64_t)b + c > UINT64_C(0x100000000)) { fallback = 1; break; }
        result = ~ss_native_crc32_raw(~a, GPTR(b), c); break;
    case 0x019774c2:
        if ((uint64_t)object + a > UINT64_C(0x100000000)) { fallback = 1; break; }
        result = ~ss_native_crc32_raw(~incoming_eax, GPTR(object), a); break;
    case 0x005e5770: case 0x019773a9:
        if (b && (uint64_t)b + c > UINT64_C(0x100000000)) { fallback = 1; break; }
        if (!b && va == 0x005e5770 && c == 1) { fallback = 1; break; }
        result = va == 0x005e5770 ? ss_native_adler123(a, b ? GPTR(b) : NULL, c) :
                                   ss_native_adler122(a, b ? GPTR(b) : NULL, c);
        break;
    case 0x00530610: result = ss_native_java_hash(GPTR(a), b); break;
    case 0x007577b0: case 0x00758aa0: case 0x0153e120: case 0x0153ee50:
        if ((uint64_t)a + c > UINT64_C(0x100000000) ||
            (uint64_t)b + c > UINT64_C(0x100000000)) { fallback = 1; break; }
        result = a; copying = 1; copy_dst = a; copy_src = b; copy_len = c; break;
    default: fallback = 1; break;
    }
    if (fallback) { lifted(); return; }
    if (native_mode == 1) {
        if (writes) MEM32(write_addr) = write_value;
        if (copying && copy_len) memmove(GPTR(copy_dst), GPTR(copy_src), copy_len);
        g_eax = result; g_esp += pop; return;
    }
    if (copying && copy_len) {
        snapshot = malloc(copy_len);
        if (!snapshot) { lifted(); return; }
        memcpy(snapshot, GPTR(copy_src), copy_len);
    }
    lifted();
    int mismatch = g_eax != result || g_esp != incoming_esp + pop ||
                   (writes && MEM32(write_addr) != write_value) ||
                   (copying && copy_len && memcmp(snapshot, GPTR(copy_dst), copy_len));
    free(snapshot);
    if (mismatch && !__atomic_exchange_n(&native_mismatch[index], 1, __ATOMIC_RELAXED))
        void_log("[native-lib] MISMATCH %08x a=%08x b=%08x c=%08x d=%08x ecx=%08x eax=%08x expected=%08x actual=%08x",
                 va, a, b, c, d, object, incoming_eax, result, g_eax);
}
#endif
