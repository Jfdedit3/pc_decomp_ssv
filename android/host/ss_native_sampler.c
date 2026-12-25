/* Native form of sub_00516C00 (thiscall: { device, sampler index, has mips }, one argument: the sampler
 * description). It sends 12 or 13 sampler states with every texture bind, about 16500 SetSamplerState calls per
 * race frame, 89 % of them with the value already set. This form compares with the device's own copy and writes
 * only what changes, with the same render-thread mark as SetSamplerState; the calls that remain are all of
 * different states, so their order has no effect. A block being recorded sees every call: lifted code. */
#include "d3d9_internal.h"
#include "d3d9_thread.inc"

#define SET_SAMPLER_STATE 69u /* IDirect3DDevice9 vtable slot */

extern int ss_native_kernel_mode(void);
extern void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal);

/* The states after the call, from guest memory in the order of the original's tests. */
static void sampler_wanted(uint32_t self, uint32_t s, const uint32_t *now, uint32_t *want)
{
    uint32_t filtering = MEM32(0x00D0B4D0u), mips = MEM8(self + 8);
    int aniso = filtering > 1u && mips && (int32_t)MEM32(s + 0x18) >= 2 && (int32_t)MEM32(s + 0x0C) >= 2 &&
                (int32_t)MEM32(s + 0x20) >= 2;
    uint32_t level = MEM32(MEM32(0x00D57DA8u) + 0x620), mag = aniso ? 3u : MEM32(s + 0x0C);
    want[0] = now[0];
    want[1] = MEM32(s); want[2] = MEM32(s + 4); want[3] = MEM32(s + 8); /* ADDRESSU, V, W */
    want[4] = MEM32(s + 0x2C);                                          /* BORDERCOLOR */
    want[5] = mag == 3u ? 2u : mag;                                     /* MAGFILTER */
    want[6] = aniso ? 3u : MEM32(s + 0x18);                             /* MINFILTER */
    want[7] = mips ? MEM32(s + 0x20) : 0u;                              /* MIPFILTER */
    want[8] = MEM32(s + 0x24);                                          /* MIPMAPLODBIAS */
    want[9] = mips ? MEM32(s + 0x14) : 0u;                              /* MAXMIPLEVEL */
    want[10] = !mips ? 1u : aniso ? level : MEM32(s + 0x10);            /* MAXANISOTROPY */
    want[11] = MEM8(0x00D65534u) ? MEM32(s + 0x58) : now[11];           /* SRGBTEXTURE */
    want[12] = MEM32(s + 0x54); want[13] = MEM32(s + 0x50);             /* ELEMENTINDEX, DMAPOFFSET */
    MEM32(g_esp + 4) = level; /* the original keeps it in its argument slot */
}

/* 0 while calls are traced and with host-lean=0: then a method behind the thunk of the parallel guest has to see every call. */
static int lean_calls(void)
{
    static int allowed = -1;
    if (allowed < 0) {
        const char *traced = getenv("VOID_TRACE_CALLS"), *lean = getenv("SS_HOST_LEAN");
        allowed = !(traced && *traced) && !(lean && *lean == '0');
    }
    return allowed;
}

/* The method in the guest's vtable is the device's own one of this slot: directly, or (parallel guest) behind the
 * thunk that takes the host lock around it. A traced or replaced method has to see every call. */
static int own_setter(d3d_device *d, uint32_t method, uint32_t vtable_slot, int parallel)
{
    if (void_resolve(method) == d->com.cls->methods[vtable_slot]) return 1;
    const char *name = parallel && lean_calls() ? void_thunk_name(method) : NULL;
    size_t n = strlen(d->com.cls->name);
    return name && !strncmp(name, d->com.cls->name, n) && name[n] == '#' && (uint32_t)atoi(name + n + 1) == vtable_slot;
}

void ss_native_sampler_bind(void (*lifted)(void))
{
    static uint32_t setter; /* guest address of the device's own SetSamplerState, once checked */
    int mode = ss_native_kernel_mode();
    if (!mode) { lifted(); return; }
    /* The thunk held the host lock for each of the 13 calls; here once for all, checks included, so a thread that
     * begins a block or replaces the device comes wholly before or after. The lifted form runs without it. */
    int locked = void_parallel_guest();
    if (locked) void_host_lock();
#define LIFTED() do { if (locked) void_host_unlock(); lifted(); return; } while (0)
    d3d_device *d = g_d3d_device;
    uint32_t self = g_ecx, sp = g_esp;
    if (!d || d->recording) LIFTED();
    uint32_t dev = MEM32(self), slot = MEM32(self + 4); /* 16-19 are sent as samplers 257-260: slots 16-19 */
    if (dev != d->com.guest || slot >= 20u) LIFTED();
    uint32_t vtable = MEM32(dev), method = MEM32(vtable + 4u * SET_SAMPLER_STATE);
    if (method != setter) {
        if (!own_setter(d, method, SET_SAMPLER_STATE, locked)) LIFTED();
        setter = method;
    }
    uint32_t want[14], *now = d->st.ss[slot], arg = MEM32(sp + 4);
    uint32_t ecx_out = MEM8(0x00D65534u) ? vtable : dev;
    sampler_wanted(self, arg, now, want);
    if (locked && mode != 1) void_host_unlock();
    if (mode == 1) {
        uint32_t changed = 0;
        for (unsigned i = 0; i < 14; ++i) changed |= (uint32_t)(now[i] != want[i]) << i;
        for (; changed; changed &= changed - 1) {
            unsigned i = (unsigned)__builtin_ctz(changed);
            now[i] = want[i];
            D3D_RT_DIRTY(d, now[i]);
        }
        if (locked) void_host_unlock();
        g_eax = D3D_OK; g_ecx = ecx_out; g_edx = method; g_esp = sp + 8;
        return;
    }
    uint32_t b = g_ebx, si = g_esi, di = g_edi, bp = g_ebp;
    MEM32(sp + 4) = arg;
    lifted(); /* the lifted result stays authoritative */
    ss_native_kernel_verified(4, 0x00516C00u, !memcmp(now, want, sizeof want) && g_eax == D3D_OK && g_ecx == ecx_out &&
                              g_edx == method && g_esp == sp + 8 && g_ebx == b && g_esi == si && g_edi == di && g_ebp == bp);
}

/* Native form of sub_00515DA0 (thiscall: the effect, one argument: a technique's table { +0x4C count, +0x50 passes of 0xE0
 * bytes }). For each pass whose stamp has changed it sends the vertex constants (list at +0x40), the pixel constants (+0x68)
 * and two lists of textures (+0x90, +0xB8, still lifted). The constants are about 14000 SetVertexShaderConstantF and
 * SetPixelShaderConstantF calls per race frame, most of one register, each through the method table and the host lock. Here
 * the lock is taken once and the registers are copied straight into the device's state, marked for the render thread as the
 * two methods do it: only when a value differs. The textures are bound without the lock; after them the device is looked at
 * again, and if its setters may not be left out any more (a state block began to record), the lifted lists go on. Like the
 * other kernels this one does not write what the original leaves below esp (the arguments of its removed debug prints). */
#define SET_VERTEX_CONSTANTS 94u
#define SET_PIXEL_CONSTANTS 109u
#define VERTEX_REGISTERS 256u
#define PIXEL_REGISTERS 224u
extern int d3d_trace_active(void);
extern void sub_00515B10(void), sub_00515BD0(void), sub_00515C90(void), sub_00515D20(void);

typedef uint64_t const_reg __attribute__((vector_size(16), aligned(4)));
typedef struct { const_reg *vertex, *pixel; uint32_t *dirty; int *sent; } const_sink;
_Static_assert(sizeof(((d3d_state *)0)->vs_f) == VERTEX_REGISTERS * 16u && sizeof(((d3d_state *)0)->ps_f) == PIXEL_REGISTERS * 16u,
               "register files");

/* A list of constants, { +0xC count, +0x10 entries { description { +4 register, +0xC count }, data, - } }, and edx as the lifted
 * loop leaves it. sub_00515B10 (vertex) and sub_00515BD0 (pixel) stop at certain entries, their twins sub_00515890 and
 * sub_00515950 (`all`) send every one. */
static inline __attribute__((always_inline)) uint32_t send_constants(const const_sink *to, uint32_t list, int pixel, int all, uint32_t method, uint32_t edx)
{
    const_reg *file = pixel ? to->pixel : to->vertex;
    uint32_t base = (uint32_t)(pixel ? offsetof(d3d_state, ps_f) : offsetof(d3d_state, vs_f));
    uint32_t limit = pixel ? PIXEL_REGISTERS : VERTEX_REGISTERS, entry = MEM32(list + 0x10);
    for (uint32_t n = MEM32(list + 0xC); n; --n, entry += 12) {
        uint32_t description = MEM32(entry), start = MEM32(description + 4);
        if (!all && start == 0xFFFFFFFFu) return pixel ? edx : start;
        uint32_t count = MEM32(description + 0xC), data = MEM32(entry + 4);
        if (!all && pixel && count == 0xC0u) return count;      /* the whole file is not sent */
        edx = !all && pixel ? data : method;
        if (start + count > limit) continue;            /* D3DERR_INVALIDCALL, which nobody looks at */
        *to->sent = 1;
        const_reg *out = file + start, changed = { 0, 0 };
        const const_reg *in = (const const_reg *)GPTR(data);
        _Pragma("clang loop vectorize(disable) unroll(disable)")
        for (uint32_t i = 0; i < count; ++i) { const_reg v = in[i]; changed |= v ^ out[i]; out[i] = v; }
        if (changed[0] | changed[1]) {
            uint32_t at = base + start * 16u;
            for (uint32_t piece = at / 64u; piece <= (at + count * 16u - 1u) / 64u; ++piece) to->dirty[piece >> 5] |= 1u << (piece & 31u);
        }
    }
    return edx;
}

static int constant_marks_equal(const uint32_t *a, const uint32_t *b)
{
    for (uint32_t piece = offsetof(d3d_state, vs_f) / 64u; piece <= (offsetof(d3d_state, ps_f) + sizeof(((d3d_state *)0)->ps_f) - 1u) / 64u; ++piece)
        if ((a[piece >> 5] ^ b[piece >> 5]) >> (piece & 31u) & 1u) return 0;
    return 1;
}

/* native-lib-verify: the native form works on copies, then the lifted one runs and stays authoritative */
static __attribute__((noinline)) void verify_constants(d3d_device *d, uint32_t vertex_method, void (*lifted)(void))
{
    const_reg vertex[VERTEX_REGISTERS], pixel[PIXEL_REGISTERS];
    uint32_t dirty[D3D_RT_DIRTY_WORDS], self = g_ecx, sp = g_esp, table = MEM32(sp + 4);
    uint32_t eax = g_eax, edx = g_edx, b = g_ebx, si = g_esi, di = g_edi, bp = g_ebp;
    uint32_t first = table + 0x50, end = first + 0xE0u * MEM32(table + 0x4C), clear[2] = { 0, 0 };
    int sent = d->constants_dirty, textures = 0, good = 1;
    const const_sink copy = { vertex, pixel, dirty, &sent };
    memcpy(vertex, d->st.vs_f, sizeof vertex);
    memcpy(pixel, d->st.ps_f, sizeof pixel);
    memcpy(dirty, d3d_rt_dirty_bits, sizeof dirty);
    for (uint32_t pass = first; pass < end; pass += 0xE0) {
        for (int k = 0; k < 2; ++k) {
            uint32_t list = pass + (k ? 0x68u : 0x40u), stamp = MEM32(list + 0x24);
            if (stamp == MEM32(pass + 4u * (uint32_t)k)) continue;
            edx = send_constants(&copy, list, k, 0, vertex_method, MEM32(0x00D65B80u));
            if (MEM32(list + 8)) { edx = self; clear[k] = 1; }
        }
        textures |= MEM32(pass + 0xB4) != MEM32(pass + 8) || MEM32(pass + 0xDC) != MEM32(pass + 0xC);
        eax = MEM32(pass + 0xDC);
    }
    lifted();
    for (uint32_t pass = first; pass < end; pass += 0xE0)
        good &= MEM32(pass) == MEM32(pass + 0x64) && MEM32(pass + 4) == MEM32(pass + 0x8C);
    good &= (!clear[0] || !MEM32(self + 0x640)) && (!clear[1] || !MEM32(self + 0x648));
    good &= !memcmp(vertex, d->st.vs_f, sizeof vertex) && !memcmp(pixel, d->st.ps_f, sizeof pixel) && constant_marks_equal(dirty, d3d_rt_dirty_bits);
    good &= sent == d->constants_dirty && g_ecx == self && g_esp == sp + 8 && g_ebx == b && g_esi == si && g_edi == di && g_ebp == bp;
    if (!textures) good &= g_eax == eax && g_edx == edx;
    ss_native_kernel_verified(7, 0x00515DA0u, good);
}

/* The device if its two constant setters are its own and every call may be left out, else NULL. methods: their guest addresses. */
static inline __attribute__((always_inline)) d3d_device *constant_device(uint32_t methods[2], int locked)
{
    static uint32_t checked[2]; /* the methods, once checked */
    d3d_device *d = g_d3d_device;
    uint32_t game = MEM32(0x00D57DA8u), device = game ? MEM32(game + 0x578) : 0;
    if (!d || d->recording || !device || device != d->com.guest || d3d_trace_active()) return NULL;
    uint32_t vtable = MEM32(device);
    methods[0] = MEM32(vtable + 4u * SET_VERTEX_CONSTANTS);
    methods[1] = MEM32(vtable + 4u * SET_PIXEL_CONSTANTS);
    if (methods[0] != checked[0] || methods[1] != checked[1]) {
        if (!lean_calls() || !own_setter(d, methods[0], SET_VERTEX_CONSTANTS, locked) || !own_setter(d, methods[1], SET_PIXEL_CONSTANTS, locked)) return NULL;
        checked[0] = methods[0];
        checked[1] = methods[1];
    }
    return d;
}

static inline __attribute__((always_inline)) const_sink constant_state(d3d_device *d)
{
    return (const_sink){ (const_reg *)d->st.vs_f, (const_reg *)d->st.ps_f, d3d_rt_dirty_bits, &d->constants_dirty };
}

/* One list of the pass in g_esi by its lifted function, without the host lock like any lifted code */
static __attribute__((noinline)) void lifted_list(void (*function)(void), uint32_t list, uint32_t sp, int locked)
{
    if (locked) void_host_unlock();
    g_edx = MEM32(0x00D65B80u);
    g_eax = MEM32(g_esi + 0x14) ? MEM32(g_esi + 0x14) : g_edx;
    g_ecx = list; g_edi = 0;
    g_esp = sp - 24;
    MEM32(sp - 24) = RECOMP_RETADDR;
    function();
    if (locked) void_host_lock();
}

void ss_native_constants(void (*lifted)(void))
{
    int mode = ss_native_kernel_mode();
    if (!mode) { lifted(); return; }
    int locked = void_parallel_guest();
    if (locked) void_host_lock();
    uint32_t methods[2];
    d3d_device *d = constant_device(methods, locked);
    if (!d) LIFTED();
    if (mode != 1) {
        if (locked) void_host_unlock();
        verify_constants(d, methods[0], lifted);
        return;
    }
    uint32_t self = g_ecx, sp = g_esp, table = MEM32(sp + 4), pass = table + 0x50, end = pass + 0xE0u * MEM32(table + 0x4C);
    uint32_t eax = g_eax, edx = g_edx, b = g_ebx, si = g_esi, di = g_edi, bp = g_ebp;
    const_sink state = constant_state(d);
    MEM32(sp - 4) = self; MEM32(sp - 8) = b; MEM32(sp - 12) = bp; MEM32(sp - 16) = si;
    if (pass < end) MEM32(sp - 20) = di;
    g_ebx = table; g_ebp = end;
    for (; pass < end; pass += 0xE0) {
        g_esi = pass;
        for (int k = 0; k < 2; ++k) {                   /* the lists at +0x40 and +0x68: { +8 anything sent, +0x24 stamp } */
            uint32_t list = pass + (k ? 0x68u : 0x40u);
            if (MEM32(list + 0x24) == MEM32(pass + 4u * (uint32_t)k)) continue;
            if (__builtin_expect(d != NULL, 1)) edx = send_constants(&state, list, k, 0, methods[0], MEM32(0x00D65B80u));
            else { lifted_list(k ? sub_00515BD0 : sub_00515B10, list, sp, locked); edx = g_edx; }
            uint32_t some = MEM32(list + 8);
            MEM32(pass + 4u * (uint32_t)k) = MEM32(list + 0x24);
            if (some) { edx = self; MEM32(self + (k ? 0x648u : 0x640u)) = 0; }
        }
        for (uint32_t k = 0; k < 2; ++k) {              /* the textures */
            uint32_t list = pass + 0x90 + 0x28 * k;
            eax = MEM32(list + 0x24);
            if (__builtin_expect(eax == MEM32(pass + 8 + 4 * k), 1)) continue;
            lifted_list(k ? sub_00515D20 : sub_00515C90, list, sp, locked);
            eax = g_eax; edx = g_edx;
            d = constant_device(methods, locked);
            if (d) state = constant_state(d);
            uint32_t some = MEM32(list + 8);
            MEM32(pass + 8 + 4 * k) = MEM32(list + 0x24);
            if (some) { edx = self; MEM32(self + 0x650 + 8 * k) = 0; }
        }
    }
    if (locked) void_host_unlock();
    g_eax = eax; g_ecx = self; g_edx = edx; g_esp = sp + 8;   /* the original pops ecx */
    g_ebx = b; g_esi = si; g_edi = di; g_ebp = bp;
}

/* sub_00515890 (vertex) and sub_00515950 (pixel), thiscall with the list, no arguments */
static inline __attribute__((always_inline)) void constant_list(int pixel, uint32_t va, void (*lifted)(void))
{
    int mode = ss_native_kernel_mode();
    if (!mode) { lifted(); return; }
    uint32_t list = g_ecx, sp = g_esp, n = MEM32(list + 0xC), methods[2];
    int locked = void_parallel_guest();
    if (locked) void_host_lock();
    d3d_device *d = constant_device(methods, locked);
    if (!d) LIFTED();
    /* the last call leaves ecx = its first register, edx = the method */
    uint32_t ecx = n ? MEM32(MEM32(MEM32(list + 0x10) + 12u * (n - 1u)) + 4) : list, edx = n ? methods[pixel] : g_edx;
    if (mode == 1) {
        const const_sink state = constant_state(d);
        send_constants(&state, list, pixel, 1, 0, 0);
        if (locked) void_host_unlock();
        g_eax = n; g_ecx = ecx; g_edx = edx; g_esp = sp + 4;
        return;
    }
    if (locked) void_host_unlock();
    const_reg file[VERTEX_REGISTERS];
    const void *own = pixel ? (const void *)d->st.ps_f : (const void *)d->st.vs_f;
    size_t size = pixel ? sizeof d->st.ps_f : sizeof d->st.vs_f;
    uint32_t dirty[D3D_RT_DIRTY_WORDS], b = g_ebx, si = g_esi, di = g_edi, bp = g_ebp;
    int sent = d->constants_dirty;
    const const_sink copy = { file, file, dirty, &sent };
    memcpy(file, own, size);
    memcpy(dirty, d3d_rt_dirty_bits, sizeof dirty);
    send_constants(&copy, list, pixel, 1, 0, 0);
    lifted(); /* stays authoritative */
    ss_native_kernel_verified(7, va, !memcmp(file, own, size) && !memcmp(dirty, d3d_rt_dirty_bits, sizeof dirty) && sent == d->constants_dirty &&
                              g_eax == n && g_ecx == ecx && g_edx == edx && g_esp == sp + 4 && g_ebx == b && g_esi == si && g_edi == di && g_ebp == bp);
}

void ss_native_vertex_constants(void (*lifted)(void)) { constant_list(0, 0x00515890u, lifted); }
void ss_native_pixel_constants(void (*lifted)(void)) { constant_list(1, 0x00515950u, lifted); }
