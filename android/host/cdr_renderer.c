#include "cdr_renderer.h"
#include "host.h"
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <stdatomic.h>

static const char *renderer_env(void)
{
    const char *r = getenv("PORT_RENDERER");
    if (!r || !*r) r = getenv("PORT_OPTION_RENDERER");
    if (!r || !*r) r = getenv("CRASHDAY_RENDERER");
    return r && r[0] ? r : "gles";
}

/* Owner's decision of 2026-12-23: this package offers OpenGL ES only. The Vulkan sources stay; a build with
 * -DSS_VULKAN_RENDERER=1 (and the mode back in port.json) offers them again. A "vulkan" still stored by an
 * earlier version, in the launcher's file or in an old start intent, starts OpenGL ES. */
#ifndef SS_VULKAN_RENDERER
#define SS_VULKAN_RENDERER 0
#endif

/* Launch configuration is immutable once game/render threads start. Publish
 * both choices together, avoiding environment scans in every draw/state call. */
static pthread_once_t renderer_once = PTHREAD_ONCE_INIT;
static _Atomic int selected_kind = -2;
static int selected_driver;
static void select_renderer(void)
{
    const char *r = renderer_env();
    int kind = !strcmp(r, "gles") ? 0 :
        (!strcmp(r, "vulkan") || !strcmp(r, "turnip") || !strcmp(r, "panvk") ||
         !strncmp(r, "vulkan-", 7)) ? 1 : -1;
#if !SS_VULKAN_RENDERER
    if (kind) {
        void_log("[renderer] \"%s\" is not offered in this package: OpenGL ES", r);
        kind = 0;
    }
#endif
    const char *d = getenv("CRASHDAY_VULKAN_DRIVER");
    if (!d || !*d) d = r;
    selected_driver = (!strcmp(d, "turnip") || !strcmp(d, "vulkan-turnip")) ? 1 :
        (!strcmp(d, "panvk") || !strcmp(d, "vulkan-panvk")) ? 2 : 0;
    atomic_store_explicit(&selected_kind, kind, memory_order_release);
}

int cdr_renderer_kind(void)
{
    int kind = atomic_load_explicit(&selected_kind, memory_order_acquire);
    if (kind == -2) {
        pthread_once(&renderer_once, select_renderer);
        kind = atomic_load_explicit(&selected_kind, memory_order_acquire);
    }
    return kind;
}

int cdr_renderer_is_vulkan(void) { return cdr_renderer_kind() == 1; }
int cdr_vulkan_driver_kind(void) { (void)cdr_renderer_kind(); return selected_driver; }

int cdr_renderer_loads_dxvk(void) { return 0; }

const char *cdr_renderer_id(void)
{
    if (cdr_renderer_kind() < 0) return "rejected";
    if (!cdr_renderer_is_vulkan()) return "gles";
    int d = cdr_vulkan_driver_kind();
    return d == 1 ? "turnip" : d == 2 ? "panvk" : "vulkan";
}
