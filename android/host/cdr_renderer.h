/* Which backend presents frames. GLES is the default when CRASHDAY_RENDERER
 * is unset, so the existing GL host tests keep their path. "dxvk" is rejected:
 * neither backend loads DXVK. */
#ifndef CDR_RENDERER_H
#define CDR_RENDERER_H

/* 0 GLES, 1 Vulkan (vendor, Turnip or PanVK), -1 rejected. */
int cdr_renderer_kind(void);
/* Owner's decision of 2026-12-23: the package offers OpenGL ES only. The Vulkan sources stay; build_android.py --vulkan
 * (-DSS_VULKAN_RENDERER=1, and the mode back in port.json) compiles them in and offers them again. Without it the answer
 * is a constant, so the compiler drops every Vulkan branch and nothing refers to cdr_vk*.c. */
#ifndef SS_VULKAN_RENDERER
#define SS_VULKAN_RENDERER 0
#endif
#if SS_VULKAN_RENDERER
int cdr_renderer_is_vulkan(void);
#else
static inline int cdr_renderer_is_vulkan(void) { return 0; }
#endif
/* 0 system ICD, 1 Turnip, 2 PanVK. Honors CRASHDAY_VULKAN_DRIVER when set. */
int cdr_vulkan_driver_kind(void);
/* Always 0. A stock or mod session never loads DXVK. */
int cdr_renderer_loads_dxvk(void);
const char *cdr_renderer_id(void);

/* cdr_renderer_failure.c (Android only): the launcher's renderer failure policy (renderer_failure.h). A backend
 * whose start fails names the cause first (cdr_start_error; the first one is kept). cdr_renderer_failed records a
 * start failure (device_lost 0) or a lost GPU device (1) for the launcher and stops the game: GameActivity reads it
 * (nativeRendererFailure), Launch.rendererFailed opens the launcher, which offers the next renderer; no backend or
 * driver replaces the chosen one. Any thread; it does not return. */
void cdr_renderer_failure_init(void);
void cdr_start_error(const char *format, ...) __attribute__((format(printf, 1, 2)));
const char *cdr_start_error_text(void);
void cdr_renderer_presented(void);                  /* a frame the display took (void_android_frame_presented) */
int cdr_renderer_has_presented(void);
int cdr_renderer_qa_start(void);
__attribute__((noreturn)) void cdr_renderer_failed(int device_lost, const char *reason);

#endif
