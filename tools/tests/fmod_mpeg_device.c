/* Device test of the native FMOD MPEG and EQ kernels: runs the real lifted decoder (0x10080ECA of
 * fmodex.dll) on real MPEG frames, once with the lifted bodies and once with the kernels, and compares
 * PCM and decoder state. Built and started by tools/test_fmod_mpeg_device.py.
 * Arguments: DLL STREAMS verify MASK | eq CASES | bench LAYER CHANNELS REPEATS MASK... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>
#include "recomp_types.h"
struct recomp_cpu void_cpu_global;
void (*recomp_yield_hook)(void);
volatile long g_mach_waiters;
ptrdiff_t g_mem_base;
uint16_t g_seg_cs, g_seg_ds, g_seg_es, g_seg_fs, g_seg_gs, g_seg_ss;
#define G ((uint8_t *)0x2000000000ull)
#define M32(a) (*(uint32_t *)(G + (uint32_t)(a)))
void sub_1005B108(void); void sub_1007F335(void); void sub_10080ECA(void);
void void_lift_trap(uint32_t a, const char *s) { printf("TRAP %08X %s\n", a, s); exit(3); }
recomp_func_t void_resolve(uint32_t a) { printf("RESOLVE %08X\n", a); exit(3); }
#define STUB(n) void n(void) { printf("STUB " #n "\n"); exit(3); }
STUB(void_data_dir)
int ss_audio_entry(uint32_t a) { return 0; }
void void_cpuid(uint32_t l, uint32_t s) { printf("STUB cpuid\n"); exit(3); }
int void_lift32_span(uintptr_t m, unsigned b, unsigned w, uint32_t pc) { return 1; }
int void_log(const char *f, ...) { return 0; }

static uint32_t mask;
int ss_fmod_native_dsp_enabled(uint32_t a) {
    return a == 0x10081F65 ? mask & 1 : a == 0x100865A4 ? mask >> 1 & 1 : a == 0x10085997 ? mask >> 2 & 1 : a == 0x10081C3F ? mask >> 3 & 1 : a == 0x1005B108 ? mask >> 5 & 1 : a == 0x100824F8 ? mask >> 6 & 1 : a == 0x10083E8E ? mask >> 7 & 1 : mask >> 4 & 1; }

static int perf_fd = -1;
static void perf_open(void) {
    struct perf_event_attr a = { .type = PERF_TYPE_HARDWARE, .size = sizeof a, .config = PERF_COUNT_HW_CPU_CYCLES, .exclude_kernel = 1, .exclude_hv = 1 };
    perf_fd = (int)syscall(__NR_perf_event_open, &a, 0, -1, -1, 0);
}
static uint64_t cycles(void) {
    uint64_t v = 0;
    if (perf_fd >= 0 && read(perf_fd, &v, 8) == 8) return v;
    struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec * 1000000000ull + t.tv_nsec;
}
enum { STACK = 0x00200000, OBJ = 0x00300000, WF = 0x00301000, ST = 0x00310000, IN = 0x00320000, OUT = 0x00330000, LEN = 0x00340000 };
static void call(void (*f)(void), uint32_t ecx) {
    struct recomp_cpu *c = void_cpu();
    c->c_ecx = ecx; c->c_ebx = 0xB; c->c_esi = 0x51; c->c_edi = 0xD1; c->c_ebp = 0xEB; f();
    if (c->c_ebx != 0xB || c->c_esi != 0x51 || c->c_edi != 0xD1 || c->c_ebp != 0xEB || c->c_fp_sp != 128 || c->c_fp_top) {
        printf("ABI broken ebx=%x esi=%x edi=%x ebp=%x fp_sp=%d top=%d\n", c->c_ebx, c->c_esi, c->c_edi, c->c_ebp, c->c_fp_sp, c->c_fp_top); exit(4); }
}
static void init(int nch) {
    memset(G + OBJ, 0, 0x1000); memset(G + WF, 0, 0x1000); memset(G + ST, 0, 0x5000);
    M32(OBJ + 0x20) = WF; M32(OBJ + 0x104) = ST; M32(WF + 0x104) = nch;
    M32(ST + 18504) = -1; M32(ST + 18596) = 1; M32(ST + 9280) = (ST + 4623) & ~15u;
}
static int decode(const uint8_t *p, uint32_t n) {
    memcpy(G + IN, p, n);
    M32(STACK) = 0xDEAD0000; M32(STACK + 4) = IN; M32(STACK + 8) = OUT; M32(STACK + 12) = LEN; void_cpu()->c_esp = STACK;
    call(sub_10080ECA, OBJ);
    if (void_cpu()->c_esp != STACK + 16) { printf("esp %x\n", void_cpu()->c_esp); exit(4); }
    return void_cpu()->c_eax;
}
struct stream { char name[33]; uint32_t layer, ch, rate, n; const uint8_t *data; };
static struct stream s[256]; static uint32_t ns;
static uint8_t *slurp(const char *p, long *n) { FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(2); } fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f); uint8_t *b = malloc(*n); if (fread(b, 1, *n, f) != *n) exit(2); fclose(f); return b; }
static uint32_t rd(const uint8_t **p) { uint32_t v; memcpy(&v, *p, 4); *p += 4; return v; }

static uint32_t rng = 0x12345678;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static float rf(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) / 16777216.0f; }
#define MF(a) (*(float *)(G + (uint32_t)(a)))
enum { EQ = 0x00400000, EIN = 0x00410000, EOUT = 0x00430000, EN = 0x00450000 };
static int eq_test(int cases) {
    static uint8_t in[0x50000], a[0x50000]; int bad = 0, nonfin = 0; uint64_t cyc[2][3] = {{0}}, smp[3] = {0};
    for (int t = 0; t < cases; ++t) {
        uint32_t ch = t % 8 == 7 ? 6 : 1 + (t & 1), n = t % 5 == 0 ? rnd() % 40 : 1024, inplace = t % 7 == 3, pat = t % 11;
        memset(G + EQ, 0, 0x50000);
        for (uint32_t k = 0; k < 0x400; k += 4) MF(EQ + k) = rf(-1, 1);
        M32(EQ + 36) = pat == 5 ? 1 : 0xFFFF;
        double r = rf(0.1f, 0.999f), w = rf(0.01f, 3.1f);
        MF(EQ + 584) = rf(1, 2); MF(EQ + 588) = (float)(-2 * r * cos(w)); MF(EQ + 592) = (float)(r * r);
        MF(EQ + 596) = rf(-2, 2); MF(EQ + 600) = rf(-2, 2); MF(EQ + 604) = rf(-2, 2);
        for (int k = 0; k < 3; ++k) MF(EQ + 316 + 4 * k) = MF(EQ + 304 + 4 * k);
        
        MF(0x100EF3F8) = t & 2 ? 1e-18f : -1e-18f;
        for (uint32_t k = 0; k < n * ch; ++k) MF(EIN + 4 * k) = pat == 1 ? 0 : pat == 2 ? rf(-1e-20f, 1e-20f) : pat == 3 ? rf(-30000, 30000) : rf(-1, 1);
        memcpy(in, G + EQ, sizeof in); float bias = MF(0x100EF3F8), ba = 0; uint32_t ra = 0;
        for (int k = 0; k < 2; ++k) {
            memcpy(G + EQ, in, sizeof in); MF(0x100EF3F8) = bias; mask = k ? 32 : 0;
            M32(STACK) = 0xDEAD0000; M32(STACK + 4) = EIN; M32(STACK + 8) = inplace ? EIN : EOUT; M32(STACK + 12) = n; M32(STACK + 16) = ch; M32(STACK + 20) = 0;
            void_cpu()->c_esp = STACK; uint64_t t0 = cycles(); call(sub_1005B108, EQ); t0 = cycles() - t0;
            if (void_cpu()->c_esp != STACK + 24) { printf("esp\n"); exit(4); }
            if (n == 1024 && ch < 3 && pat != 5 && t % 13 != 5) { cyc[k][ch] += t0; if (k) smp[ch] += n; }
            if (!k) { memcpy(a, G + EQ, sizeof a); ba = MF(0x100EF3F8); ra = void_cpu()->c_eax; }
        }
        for (uint32_t k = 0; k < sizeof a; k += 4) if (MF(EQ + k) != MF(EQ + k)) { float f; memcpy(&f, a + k, 4); if (f != f) { nonfin++; M32(EQ + k) = *(uint32_t *)(a + k); } }
        if (memcmp(a, G + EQ, sizeof a) || memcmp(&ba, G + 0x100EF3F8, 4) || ra != void_cpu()->c_eax) {
            uint32_t k = 0; while (k < sizeof a && a[k] == G[EQ + k]) ++k; if (++bad < 6) printf("EQ FAIL t=%d ch=%u n=%u pat=%u at +%x lifted=%08X native=%08X\n", t, ch, n, pat, k, *(uint32_t *)(a + (k & ~3)), M32(EQ + (k & ~3))); }
    }
    printf("EQ cases=%d bad=%d (NaN words ignored %d); cycles per frame mono lifted %.1f native %.1f, stereo lifted %.1f native %.1f\n", cases, bad, nonfin,
        (double)cyc[0][1] / smp[1], (double)cyc[1][1] / smp[1], (double)cyc[0][2] / smp[2], (double)cyc[1][2] / smp[2]);
    return bad;
}
int main(int argc, char **argv) {
    long n; setvbuf(stdout, 0, _IOLBF, 0);
    if (mmap(G, 0x100000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) { perror("mmap"); return 2; }
    uint8_t *pe = slurp(argv[1], &n); uint32_t h = *(uint32_t *)(pe + 0x3c), sec = h + 24 + *(uint16_t *)(pe + h + 20), cnt = *(uint16_t *)(pe + h + 6);
    for (uint32_t i = 0; i < cnt; ++i) { uint32_t *q = (uint32_t *)(pe + sec + 40 * i); uint32_t sz = q[4] < q[2] || !q[2] ? q[4] : q[2]; memcpy(G + 0x10000000 + q[3], pe + q[5], sz); }
    const uint8_t *p = slurp(argv[2], &n); ns = rd(&p);
    for (uint32_t i = 0; i < ns; ++i) { memcpy(s[i].name, p, 32); p += 32; s[i].layer = rd(&p); s[i].ch = rd(&p); s[i].rate = rd(&p); s[i].n = rd(&p); s[i].data = p; for (uint32_t k = 0; k < s[i].n; ++k) { uint32_t l = rd(&p); p += l; } }
    struct recomp_cpu *c = void_cpu(); c->c_fpu_cw = 0x27F; c->c_fpu_tw = 0xFFFF; c->c_fp_sp = 128; c->c_esp = STACK; c->c_mxcsr = 0x1F80; c->c_fp_round_mask = c->c_fp_store_mask = ~0ull;
    M32(STACK) = 0xDEAD0000; call(sub_1007F335, 0); printf("init eax=%u window=%08X\n", c->c_eax, M32(0x101C00F8));
    perf_open();
    if (!strcmp(argv[3], "eq")) return eq_test(argc > 4 ? atoi(argv[4]) : 4000) != 0;
    if (!strcmp(argv[3], "verify")) {
        uint32_t m = argc > 4 ? strtoul(argv[4], 0, 0) : 7; uint64_t tot = 0, dif = 0, big = 0, stw = 0, stt = 0; double worst = 999, se = 0, ss = 0; int maxd = 0;
        static int16_t a[1152 * 2 * 200], b[1152 * 2 * 200]; static uint8_t sa[0x4900];
        uint32_t frames[4] = {0};
        for (uint32_t i = 0; i < ns; ++i) {
            uint32_t len[2] = {0, 0}, err[2] = {0, 0};
            for (int k = 0; k < 2; ++k) {
                mask = k ? m : 0; init(s[i].ch); const uint8_t *q = s[i].data;
                for (uint32_t f = 0; f < s[i].n; ++f) { uint32_t l = rd(&q); memset(G + OUT, 0x5A, 9216); M32(LEN) = 0; if (decode(q, l)) err[k]++; q += l;
                    memcpy((uint8_t *)(k ? b : a) + len[k], G + OUT, M32(LEN)); len[k] += M32(LEN); if (!k) frames[s[i].layer]++; }
                if (!k) memcpy(sa, G + ST, sizeof sa);
            }
            uint64_t d = 0; double e = 0, w = 0; uint32_t cntw = len[0] / 2;
            for (uint32_t k = 0; k < cntw; ++k) { int x = a[k] - b[k]; if (x) { d++; if (abs(x) > maxd) maxd = abs(x); if (abs(x) > 1) big++; } e += (double)x * x; w += (double)a[k] * a[k]; }
            uint32_t sw = 0; for (uint32_t k = 0x1200; k < 0x4844; k += 4) { stt++; if (memcmp(sa + k, G + ST + k, 4)) { float x, y; memcpy(&x, sa + k, 4); memcpy(&y, G + ST + k, 4); if (x != y) sw++; } }
            if (d || sw || len[0] != len[1] || err[0] != err[1] || argc > 5) printf("%-30s L%u ch%u n=%u err=%u/%u len=%u/%u diff=%llu state=%u snr=%.1f\n", s[i].name, s[i].layer, s[i].ch, s[i].n, err[0], err[1], len[0], len[1], (unsigned long long)d, sw, e ? 10 * log10(w / e) : 999);
            if (e && 10 * log10(w / e) < worst) worst = 10 * log10(w / e);
            tot += cntw; dif += d; se += e; ss += w; stw += sw;
        }
        printf("VERIFY mask=%u streams=%u frames L2=%u L3=%u samples=%llu differing=%llu over1=%llu maxdiff=%d state_words=%llu state_diff=%llu snr=%.1f worst=%.1f rms=%.1f\n", m, ns, frames[2], frames[3], (unsigned long long)tot, (unsigned long long)dif, (unsigned long long)big, maxd, (unsigned long long)stt, (unsigned long long)stw, se ? 10 * log10(ss / se) : 999, worst, sqrt(ss / tot));
        return dif || stw;
    }
    /* bench LAYER CH REPEATS MASKS... */
    uint32_t layer = atoi(argv[4]), ch = atoi(argv[5]), rep = atoi(argv[6]);
    for (int r = 7; r < argc; ++r) {
        uint64_t best = ~0ull, slots = 0, gr = 0; 
        mask = strtoul(argv[r], 0, 0);
        for (uint32_t t = 0; t < rep; ++t) {
            uint64_t sum = 0; slots = gr = 0;
            for (uint32_t i = 0; i < ns; ++i) if (s[i].layer == layer && s[i].ch == ch) {
                init(ch); const uint8_t *q = s[i].data; uint64_t t0 = cycles();
                for (uint32_t f = 0; f < s[i].n; ++f) { uint32_t l = rd(&q); decode(q, l); q += l; slots += M32(LEN) / 64; }
                sum += cycles() - t0;
            }
            if (sum < best) best = sum;
        }
        printf("BENCH L%u ch%u mask=%s %s=%llu slot-channels=%llu per_slot=%.1f per_sample=%.2f\n", layer, ch, argv[r], perf_fd >= 0 ? "cycles" : "ns", (unsigned long long)best, (unsigned long long)slots, (double)best / slots, (double)best / slots / 32);
    }
    return 0;
}
