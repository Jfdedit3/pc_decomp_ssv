/* CPU-authoritative RGBA32F levels only. Producer owns this bounded LRU;
 * render thread touches only atomic fields in the parent, never this list.
 * Retention belongs to the texture, not the ephemeral surface wrapper. */
typedef struct lockshadow_entry {
    struct lockshadow_entry *next;
    d3d_texture *texture;
    uint32_t face, level, mem, bytes;
    uint64_t generation, used;
    int valid, locked;
} lockshadow_entry;
static lockshadow_entry *lockshadow_head;
static uint64_t lockshadow_bytes, lockshadow_clock;
static uint64_t lockshadow_hits, lockshadow_misses, lockshadow_ineligible, lockshadow_evictions;
static int lockshadow_enabled(void)
{
    static int value = -1;
    /* Default on since gen 33 (Mali-G615 tablet race: 9-12 LockRect readbacks/frame of
     * CPU-written 291x1/250x1/61x1 RGBA32F textures cost 3-5 ms/frame of game
     * wait; ls1 26.1 -> 27.7 fps). userdata lock-shadow=0 restores readbacks. */
    if (value < 0) { const char *s = getenv("SS_LOCK_SHADOW"); value = !s || strcmp(s,"0") != 0; }
    return value;
}
void d3d_lockshadow_invalidate(d3d_texture *t)
{
    /* Conservative permanent exclusion also covers writes still queued to GL.
     * Do not inspect producer-owned entries from the render thread. */
    if (t) __atomic_store_n(&t->lockshadow_gpu, 1, __ATOMIC_RELEASE);
}
static void lockshadow_remove(lockshadow_entry **p)
{
    lockshadow_entry *e = *p;
    *p = e->next;
    void_gfree(e->mem); lockshadow_bytes -= e->bytes; free(e);
}
static void lockshadow_drop(d3d_texture *t, d3d_device *d)
{
    for (lockshadow_entry **p = &lockshadow_head; *p; ) {
        if ((t && (*p)->texture == t) || (d && (*p)->texture->dev == d)) lockshadow_remove(p);
        else p = &(*p)->next;
    }
}
void d3d_lockshadow_reset(d3d_device *d) { lockshadow_drop(NULL, d); }
static lockshadow_entry *lockshadow_find(d3d_surface *s)
{
    for (lockshadow_entry *e = lockshadow_head; e; e = e->next)
        if (e->texture == s->container && e->face == s->face && e->level == s->level) return e;
    return NULL;
}
static lockshadow_entry *lockshadow_get(d3d_surface *s)
{
    if (!lockshadow_enabled()) return NULL;
    d3d_texture *t = s->container;
    uint64_t bytes = (uint64_t)s->pitch * s->height;
    /* Exact float upload layout only; no format quantization, compression,
     * swizzle, autogen or Vulkan storage semantics enter this optimization. */
    if (!t || cdr_renderer_is_vulkan() || s->pool != D3DPOOL_DEFAULT ||
        s->format != 116 || t->rtype != D3DRTYPE_TEXTURE || t->native ||
        (t->usage & (D3DUSAGE_RENDERTARGET|D3DUSAGE_DEPTHSTENCIL|D3DUSAGE_AUTOGENMIPMAP)) ||
        __atomic_load_n(&t->lockshadow_gpu, __ATOMIC_ACQUIRE) || !bytes || bytes > 1048576) {
        ++lockshadow_ineligible; return NULL;
    }
    lockshadow_entry *e = lockshadow_find(s);
    if (!e) {
        while (lockshadow_bytes + bytes > 64u*1048576u) {
            lockshadow_entry **victim = NULL;
            for (lockshadow_entry **p = &lockshadow_head; *p; p = &(*p)->next)
                if (!(*p)->locked && (!victim || (*p)->used < (*victim)->used)) victim = p;
            if (!victim) return NULL;
            lockshadow_remove(victim); ++lockshadow_evictions;
        }
        e = calloc(1, sizeof *e);
        if (!e) return NULL;
        e->mem = void_galloc((uint32_t)bytes);
        if (!e->mem) { free(e); return NULL; }
        e->texture = t; e->face = s->face; e->level = s->level; e->bytes = (uint32_t)bytes;
        e->next = lockshadow_head; lockshadow_head = e; lockshadow_bytes += bytes;
    }
    e->used = ++lockshadow_clock;
    return e;
}
/* GLES need not preserve NaN payloads or subnormals across float transfers.
 * Retain those buffers, but require the original readback on their next lock. */
static int lockshadow_exact(lockshadow_entry *e)
{
    const uint32_t *p = (const uint32_t *)GPTR(e->mem);
    for (uint32_t i = 0; i < e->bytes / 4; ++i) {
        uint32_t magnitude = p[i] & 0x7fffffffu;
        if (magnitude >= 0x7f800000u || (magnitude && magnitude < 0x00800000u)) return 0;
    }
    return 1;
}
void d3d_lockshadow_frame(void)
{
    static uint64_t frame;
    if (!lockshadow_enabled() || ++frame % 600) return;
    void_log("[lockshadow] hits=%llu misses=%llu reason=readback-or-cold ineligible=%llu evictions=%llu bytes=%llu frame=%llu",
        (unsigned long long)lockshadow_hits, (unsigned long long)lockshadow_misses,
        (unsigned long long)lockshadow_ineligible, (unsigned long long)lockshadow_evictions,
        (unsigned long long)lockshadow_bytes, (unsigned long long)frame);
}
