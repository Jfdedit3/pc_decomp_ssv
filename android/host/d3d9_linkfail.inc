/* Render-thread failure records use the binary cache's complete source/binding key. */
#include "d3d9_retry.h"
#define PROGRAM_LINK_ATTEMPTS 3u
typedef struct link_failure {
    struct link_failure *next;
    uint64_t key[2], memory;
    unsigned attempts;
    d3d_retry retry;
    int failed, oom, shown, draw_shown;
} link_failure;
static link_failure *link_failures[256];
static uint64_t link_memory;
static _Atomic unsigned retry_scene = 1;
unsigned d3d_shader_retry_generation(void) { return atomic_load_explicit(&retry_scene, memory_order_relaxed); }
void d3d_shader_retry_scene(void) { atomic_fetch_add_explicit(&retry_scene, 1, memory_order_relaxed); }
static unsigned link_context = 1;
static link_failure *pending_link_failure;

void d3d_shader_memory_freed(void) { ++link_memory; }
uint64_t d3d_shader_memory_epoch(void) { return link_memory; }
unsigned d3d_shader_context_epoch(void) { return link_context; }

static link_failure *link_failure_get(const uint64_t key[2])
{
    unsigned slot = (unsigned)(key[0] ^ key[1]) & 255u;
    link_failure *f = link_failures[slot];
    while (f && (f->key[0] != key[0] || f->key[1] != key[1])) f = f->next;
    if (!f) {
        f = calloc(1, sizeof *f);
        if (!f) void_fatal("program failure cache allocation failed");
        f->key[0] = key[0]; f->key[1] = key[1];
        f->next = link_failures[slot]; link_failures[slot] = f;
    }
    return f;
}

static int link_failure_retry(const link_failure *f)
{
    return !f || !f->failed || d3d_retry_ready(&f->retry);
}

static void link_failure_reset(void)
{
    pending_link_failure = NULL;
    for (unsigned i = 0; i < 256; ++i) while (link_failures[i]) {
        link_failure *f = link_failures[i]; link_failures[i] = f->next; free(f);
    }
    ++link_memory; ++link_context; d3d_shader_retry_scene();
}

/* Bounded drains are used only around an actual compile/link, never a cache hit. */
static GLenum link_errors(const char *where)
{
    GLenum first = GL_NO_ERROR;
    int oom = 0;
    for (unsigned i = 0; i < 8; ++i) {
        GLenum e = glGetError();
        if (!e) break;
        if (!first) first = e;
        if (e == GL_OUT_OF_MEMORY) oom = 1;
    }
    if (first) void_log("[d3d9] program %s GL error=%04X%s", where, first, oom ? " OOM" : "");
    return oom ? GL_OUT_OF_MEMORY : first;
}

static void link_source(const char *stage, const char *source)
{
    if (!source) return;
    void_log("[d3d9] failed program %s source (%u bytes):", stage, (unsigned)strlen(source));
    while (*source) {
        size_t n = strlen(source); if (n > 900) n = 900;
        void_log("%.*s", (int)n, source); source += n;
    }
}
