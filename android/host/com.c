/* copied from crashday/android/host/com.c 2026-12-05, adapted for split_second_pc */
/* Guest COM object plumbing. */
#include "com.h"
#include <stdatomic.h>
#include <dlfcn.h>
#if SS_PARALLEL_GUEST_BUILD
#include <sys/syscall.h>
#include <unistd.h>
#endif

#define MAX_OBJECTS 65536
static void *objects[MAX_OBJECTS];
static uint32_t object_hint = 1;
static pthread_mutex_t com_lock = PTHREAD_MUTEX_INITIALIZER;

/* Recently destroyed objects with the host return addresses of their final
 * Release (lifted callers keep frame records). A later call on a stale guest
 * pointer reports which guest code dropped it. Written under com_lock. */
#define COM_GRAVE 512u
#define COM_GRAVE_FRAMES 12
typedef struct {
    uint32_t guest, index;
    const char *cls;
    uintptr_t ret[COM_GRAVE_FRAMES];
} com_grave_entry;
static com_grave_entry com_grave[COM_GRAVE];
static uint32_t com_grave_next;

static void com_grave_record(const void_com_object *object, uint32_t guest, uint32_t index)
{
    com_grave_entry *e = &com_grave[com_grave_next++ & (COM_GRAVE - 1u)];
    e->guest = guest;
    e->index = index;
    e->cls = object->cls ? object->cls->name : "?";
    memset(e->ret, 0, sizeof e->ret);
#if defined(__aarch64__)
    uintptr_t fp = (uintptr_t)__builtin_frame_address(0), low = fp;
    for (int depth = 0; depth < COM_GRAVE_FRAMES && fp >= low && fp - low < (96u << 20) && !(fp & 15); ++depth) {
        const uintptr_t *record = (const uintptr_t *)fp;
        e->ret[depth] = record[1];
        if (record[0] <= fp) break;
        fp = record[0];
    }
#endif
}

static void com_grave_report(uint32_t guest)
{
    int found = 0;
    pthread_mutex_lock(&com_lock);
    for (uint32_t n = 1; n <= COM_GRAVE; ++n) {
        const com_grave_entry *e = &com_grave[(com_grave_next - n) & (COM_GRAVE - 1u)];
        if (!e->guest || e->guest != guest) continue;
        void_log("[com] stale object %08X was %s index %u, destroyed %u releases ago; final Release from:",
            guest, e->cls, e->index, n - 1);
        for (int i = 0; i < COM_GRAVE_FRAMES && e->ret[i]; ++i) {
            Dl_info info;
            if (dladdr((void *)e->ret[i], &info) && info.dli_fbase)
                void_log("[com]   release caller libsplitsecond.so+0x%lx", (unsigned long)(e->ret[i] - (uintptr_t)info.dli_fbase));
        }
        if (++found == 2) break;
    }
    pthread_mutex_unlock(&com_lock);
    if (!found) void_log("[com] stale object %08X: not among the last %u destroyed objects", guest, COM_GRAVE);
}

#if SS_PARALLEL_GUEST_BUILD
/* Called under the host mutex by the parallel COM wrappers. */
static pid_t d3d_owner, d3d_foreign_tids[4];
static uint64_t d3d_foreign;
static const char *d3d_first_foreign;
void void_d3d_census_call(const char *site)
{
    static __thread pid_t tid;
    if (!tid) tid = (pid_t)syscall(SYS_gettid);
    if (!d3d_owner) d3d_owner = tid;
    if (tid == d3d_owner) return;
    ++d3d_foreign;
    if (!d3d_first_foreign) d3d_first_foreign = site;
    for (int i = 0; i < 4; ++i) {
        if (d3d_foreign_tids[i] == tid) break;
        if (!d3d_foreign_tids[i]) { d3d_foreign_tids[i] = tid; break; }
    }
}
void void_d3d_census_dump(void)
{
    void_log("[d3d-owner] owner=%ld foreign=%llu foreign_tids=%ld,%ld,%ld,%ld first=%s",
             (long)d3d_owner, (unsigned long long)d3d_foreign,
             (long)d3d_foreign_tids[0], (long)d3d_foreign_tids[1],
             (long)d3d_foreign_tids[2], (long)d3d_foreign_tids[3],
             d3d_first_foreign ? d3d_first_foreign : "none");
}
#endif

uint32_t void_com_vtable(void_com_class *cls)
{
    if (cls->vtable) return cls->vtable;
    uint32_t vt = void_galloc(4u * (uint32_t)cls->count);
    for (int i = 0; i < cls->count; ++i) {
        char *name = (char *)malloc(96);
        snprintf(name, 96, "%s#%d", cls->name, i);
        MEM32(vt + 4u * (uint32_t)i) = void_thunk(cls->methods[i], name);
    }
    cls->vtable = vt;
    return vt;
}

uint32_t void_com_wrap(void_com_object *object, void_com_class *cls, uint32_t extra_guest)
{
    pthread_mutex_lock(&com_lock);
    uint32_t index = 0;
    for (uint32_t n = 0; n < MAX_OBJECTS; ++n) {
        uint32_t i = (object_hint + n) % MAX_OBJECTS;
        if (i && !objects[i]) { index = i; break; }
    }
    if (!index) void_fatal("COM object table full");
    objects[index] = object;
    object_hint = index + 1;
    pthread_mutex_unlock(&com_lock);
    uint32_t guest = void_galloc(8u + extra_guest);
    MEM32(guest) = void_com_vtable(cls);
    MEM32(guest + 4) = index;
    object->cls = cls;
    object->guest = guest;
    object->refs = 1;
    return guest;
}

/* Objects called recently, by guest address: (guest << 32 | table index) in
 * one word, so a reader never sees half of an entry. Every COM call resolves
 * its `this`, and the checked path (guest page map, then the index the guest
 * object holds) was 4% of the game thread in a race. An entry is trusted only
 * while the table holds an object at that index whose guest address is the
 * one called: a release clears the table entry first. Plain words, not
 * thread-local: this library is dlopen'ed, so every TLS access went through
 * the dynamic TLS resolver. */
#define COM_RECENT 1024u   /* a race touches hundreds of textures and buffers per frame; 64 slots thrashed */
static _Atomic uint64_t com_recent[COM_RECENT];

/* The miss path, out of line: inline it made every hit save and restore five registers. */
static __attribute__((noinline)) void *com_host_miss(uint32_t guest)
{
    _Atomic uint64_t *slot = &com_recent[(guest >> 3) & (COM_RECENT - 1u)];
    if (!guest || !void_vm_readable(guest, 8)) void_lift_trap(g_cur_func, "COM call on an invalid object");
    uint32_t index = MEM32(guest + 4);
    void *object = index && index < MAX_OBJECTS ? objects[index] : NULL;
    if (!object || ((void_com_object *)object)->guest != guest) {
        com_grave_report(guest);
        void_lift_trap(g_cur_func, "COM call on a released object");
    }
    atomic_store_explicit(slot, (uint64_t)guest << 32 | index, memory_order_relaxed);
    return object;
}

void *void_com_host(uint32_t guest)
{
    uint64_t seen = atomic_load_explicit(&com_recent[(guest >> 3) & (COM_RECENT - 1u)], memory_order_relaxed);
    if (__builtin_expect(guest && (uint32_t)(seen >> 32) == guest, 1)) {
        void *object = objects[(uint32_t)seen & (MAX_OBJECTS - 1)];
        if (__builtin_expect(object && ((void_com_object *)object)->guest == guest, 1)) return object;
    }
    return com_host_miss(guest);
}

/* void_com_host without the trap: NULL for a null, unreadable or released
 * guest object. The first few misses report the final Release of the object. */
void *void_com_host_try(uint32_t guest)
{
    _Atomic uint64_t *slot = &com_recent[(guest >> 3) & (COM_RECENT - 1u)];
    uint64_t seen = atomic_load_explicit(slot, memory_order_relaxed);
    if (guest && (uint32_t)(seen >> 32) == guest) {
        void *object = objects[(uint32_t)seen & (MAX_OBJECTS - 1)];
        if (object && ((void_com_object *)object)->guest == guest) return object;
    }
    if (!guest || !void_vm_readable(guest, 8)) return NULL;
    uint32_t index = MEM32(guest + 4);
    void *object = index && index < MAX_OBJECTS ? objects[index] : NULL;
    if (object && ((void_com_object *)object)->guest != guest) object = NULL;
    if (object) atomic_store_explicit(slot, (uint64_t)guest << 32 | index, memory_order_relaxed);
    else {
        static _Atomic unsigned reports;
        if (atomic_fetch_add_explicit(&reports, 1, memory_order_relaxed) < 4) com_grave_report(guest);
    }
    return object;
}

uint32_t void_com_addref(void_com_object *object) { return (uint32_t)++object->refs; }

uint32_t void_com_release(void_com_object *object)
{
    int refs = --object->refs;
    if (refs > 0) return (uint32_t)refs;
    uint32_t guest = object->guest;
    pthread_mutex_lock(&com_lock);
    com_grave_record(object, guest, MEM32(guest + 4));
    objects[MEM32(guest + 4)] = NULL;
    pthread_mutex_unlock(&com_lock);
    MEM32(guest) = 0;
    MEM32(guest + 4) = 0;
    void_gfree(guest);
    if (object->destroy) object->destroy(object);
    else free(object);
    return 0;
}

int void_guid_equal(uint32_t guid_va, const uint8_t guid[16])
{
    return guid_va && !memcmp(GPTR(guid_va), guid, 16);
}

void void_guid_format(uint32_t g, char out[40])
{
    if (!g) { strcpy(out, "(null)"); return; }
    snprintf(out, 40, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", MEM32(g), MEM16(g + 4), MEM16(g + 6),
        MEM8(g + 8), MEM8(g + 9), MEM8(g + 10), MEM8(g + 11), MEM8(g + 12), MEM8(g + 13), MEM8(g + 14), MEM8(g + 15));
}
