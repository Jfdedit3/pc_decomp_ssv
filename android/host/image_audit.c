/* Diagnosis only (build_android.py --image-audit, never in the package): which bytes of the code sections of the mapped
 * PE images does the running game read? The package carries those sections without the bytes nobody reads
 * (tools/pack_images.py), so a new lift is checked with this build and the complete images:
 *
 *   every code section is mapped PROT_NONE; a load from it faults, is done here from a private copy, and the first read
 *   of each address is logged as `[image-audit] read VA+SIZE`. An access this file cannot repeat opens its page and is
 *   logged as `[image-audit] open`. `python tools/pack_images.py --audit splitsecond.log` compares the log. */
#include "host.h"
#include <signal.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

typedef struct { uint32_t lo, hi; uint8_t *copy; _Atomic uint8_t *seen; } audited;
static audited ranges[32];
static int range_count;
static uint32_t page;

/* The sections flagged as code, the same choice as pack_images.py: small ones stay whole there and open here. */
void void_image_audit_start(uint32_t base)
{
    if (!page) page = (uint32_t)sysconf(_SC_PAGESIZE);
    uint32_t nt = base + MEM32(base + 0x3C), table = nt + 24 + MEM16(nt + 20);
    for (uint32_t i = 0; i < MEM16(nt + 6); ++i) {
        uint32_t s = table + 40 * i, lo = base + MEM32(s + 12), hi = lo + MEM32(s + 16);
        if (!(MEM32(s + 36) & 0x20u) || MEM32(s + 16) <= 0x2000u || range_count == 32) continue;
        lo = (lo + page - 1) & ~(page - 1); hi &= ~(page - 1);
        if (lo >= hi) continue;
        audited *a = &ranges[range_count];
        a->copy = mmap(NULL, hi - lo, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        a->seen = mmap(NULL, hi - lo, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (a->copy == MAP_FAILED || a->seen == MAP_FAILED) { void_log("[image-audit] no memory"); return; }
        memcpy(a->copy, GPTR(lo), hi - lo);
        a->lo = lo; a->hi = hi;
        ++range_count;
        if (mprotect(GPTR(lo), hi - lo, PROT_NONE)) void_fatal("[image-audit] mprotect failed");
        void_log("[image-audit] section %08X-%08X", lo, hi);
    }
}

static struct fpsimd_context *vectors(ucontext_t *uc)
{
    struct _aarch64_ctx *h = (struct _aarch64_ctx *)uc->uc_mcontext.__reserved;
    while (h->magic && h->magic != FPSIMD_MAGIC) h = (struct _aarch64_ctx *)((char *)h + h->size);
    return h->magic ? (struct fpsimd_context *)h : NULL;
}

/* One or two registers of `size` bytes from `from`; extend: 0 zero, 1 sign to 64 bits, 2 sign to 32 bits. */
static int put(ucontext_t *uc, int vector, unsigned rt, const uint8_t *from, unsigned size, int extend)
{
    if (vector) {
        struct fpsimd_context *v = vectors(uc);
        if (!v) return 0;
        v->vregs[rt] = 0;
        memcpy(&v->vregs[rt], from, size);
        return 1;
    }
    uint64_t value = 0;
    memcpy(&value, from, size);
    if (extend && size < 8) {
        unsigned shift = 64 - 8 * size;
        value = (uint64_t)((int64_t)(value << shift) >> shift);
        if (extend == 2) value = (uint32_t)value;
    }
    if (rt != 31) uc->uc_mcontext.regs[rt] = value;
    return 1;
}

static uint64_t *base_register(ucontext_t *uc, unsigned rn)
{
    return rn == 31 ? (uint64_t *)&uc->uc_mcontext.sp : (uint64_t *)&uc->uc_mcontext.regs[rn];
}

/* The load at pc, done from the copy. 0: not a plain load. */
static int repeat_load(ucontext_t *uc, const uint8_t *from, unsigned *total)
{
    uint32_t op = *(const uint32_t *)uc->uc_mcontext.pc;
    unsigned rt = op & 31, rn = op >> 5 & 31, vector = op >> 26 & 1;
    if ((op & 0x3FDFFC00u) == 0x08DFFC00u || (op & 0x3FFFFC00u) == 0x38BFC000u) {      /* LDAR, LDAPR */
        *total = 1u << (op >> 30);
        return put(uc, 0, rt, from, *total, 0);
    }
    if ((op & 0x3B200C00u) == 0x38200000u) return 0;                                   /* the atomic operations */
    if ((op & 0x3B000000u) == 0x39000000u || (op & 0x3B000000u) == 0x38000000u) {      /* LDR and its kin */
        unsigned kind = op >> 22 & 3, size = 1u << (op >> 30);
        int extend = 0;
        if (vector) { if (!(kind & 1)) return 0; if (kind & 2) size = 16; }
        else if (!kind || (size == 8 && kind != 1)) return 0;                          /* a store, or a prefetch */
        else extend = kind == 1 ? 0 : kind == 2 ? 1 : 2;
        if (!put(uc, vector, rt, from, size, extend)) return 0;
        if ((op & 0x3B200400u) == 0x38000400u)                                         /* post- and pre-index */
            *base_register(uc, rn) += (uint64_t)((int64_t)((uint64_t)op << 43) >> 55);
        *total = size;
        return 1;
    }
    if ((op & 0x3A400000u) == 0x28400000u) {                                           /* LDP */
        unsigned opc = op >> 30, size = vector ? 4u << opc : opc == 2 ? 8u : 4u, mode = op >> 23 & 3;
        if (!put(uc, vector, rt, from, size, !vector && opc == 1) ||
            !put(uc, vector, op >> 10 & 31, from + size, size, !vector && opc == 1)) return 0;
        if (mode & 1) *base_register(uc, rn) += (uint64_t)(((int64_t)((uint64_t)op << 42) >> 57) * (int64_t)size);
        *total = 2 * size;
        return 1;
    }
    return 0;
}

/* From the SIGSEGV handler: 1 when the access is done or its page is open now. */
int void_image_audit_fault(uintptr_t fault, void *context)
{
    if (fault < VOID_GUEST_BASE || fault >= VOID_GUEST_BASE + VOID_GUEST_SPAN) return 0;
    uint32_t va = (uint32_t)(fault - VOID_GUEST_BASE);
    for (int i = 0; i < range_count; ++i) {
        audited *a = &ranges[i];
        if (va < a->lo || va >= a->hi) continue;
        ucontext_t *uc = context;
        unsigned size = 0;
        /* A load over the end of the section reads the next one itself. */
        if (a->hi - va >= 32 && repeat_load(uc, a->copy + (va - a->lo), &size)) {
            uc->uc_mcontext.pc += 4;
            if (size > atomic_exchange_explicit(&a->seen[va - a->lo], (uint8_t)size, memory_order_relaxed))
                void_log("[image-audit] read %08X+%u", va, size);
            return 1;
        }
        void_log("[image-audit] open %08X instruction %08X", va, *(const uint32_t *)uc->uc_mcontext.pc);
        uint32_t first = va & ~(page - 1);
        if (mprotect(GPTR(first), page, PROT_READ | PROT_WRITE)) return 0;
        return 1;
    }
    return 0;
}
