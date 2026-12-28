#include "d3d9_retry.h"

/* Optional transfers may lose their effect under memory pressure, never the game. */
enum {
    EFFECT_DEPTH = 1u, EFFECT_COLOR = 2u, EFFECT_RESOLVE_DEPTH = 4u,
    EFFECT_RESOLVE_COLOR = 8u, EFFECT_MSAA_COPY = 16u, EFFECT_PROMOTION = 32u
};
static unsigned effect_disabled, effect_warned, effect_attempted, effect_epoch;
static unsigned effect_recoveries[6], effect_retries[6];
static d3d_retry effect_cooldown[6];
static d3d_surface effect_neutral[2];
static void effect_trim(void);
static unsigned race_epoch(const d3d_device *d);

/* Errors may belong to earlier unchecked work, including glFinish. Failure path only. */
static void effect_drain(const char *where)
{
    GLenum first = GL_NO_ERROR;
    for (unsigned i = 0; i < 8; ++i) {
        GLenum error = glGetError();
        if (!error) break;
        if (!first) first = error;
    }
    if (first) void_log("[gl] %s: pending GL error %04X drained", where, first);
}

void d3d_gl_effect_reset(void);
void d3d_gl_effect_reset(void)
{
    effect_disabled = effect_warned = effect_attempted = 0;
    memset(effect_cooldown, 0, sizeof effect_cooldown);
}

static void effect_race(unsigned epoch)
{
    if (epoch == effect_epoch) return;
    effect_epoch = epoch;
    d3d_gl_effect_reset();
}

/* Reserve before loading the track: the fallback itself must not need memory at OOM. */
static void effect_neutral_init(void)
{
    if (effect_neutral[0].gl && effect_neutral[1].gl) return;
    effect_drain("neutral initialization");
    const uint32_t pixels[2] = { 0, 0xFFFFFF00u };
    for (unsigned i = 0; i < 2; ++i) {
        d3d_surface *s = &effect_neutral[i];
        if (s->gl) continue;
        s->width = s->height = 1;
        s->format = i ? 75 : 21;
        s->fmt = d3d_format_find(s->format);
        s->usage = i ? D3DUSAGE_DEPTHSTENCIL : D3DUSAGE_RENDERTARGET;
        glGenTextures(1, &s->gl);
        glActiveTexture(GL_TEXTURE0 + upload_unit);
        glBindTexture(GL_TEXTURE_2D, s->gl);
        glTexStorage2D(GL_TEXTURE_2D, 1, i ? GL_DEPTH24_STENCIL8 : GL_RGBA8, 1, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, i ? GL_DEPTH_STENCIL : GL_RGBA,
            i ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_BYTE, &pixels[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (i) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_RED);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_RED);
        }
        GLenum error = glGetError();
        if (error && error != GL_OUT_OF_MEMORY) void_fatal("GLES neutral texture failed: %04X", error);
        if (error) {
            glDeleteTextures(1, &s->gl);
            s->gl = 0;
            void_log("[gl] neutral texture reservation ran out of memory; skip unavailable effects");
        }
    }
    active_unit = (GLint)upload_unit;
    unit_tex[upload_unit] = unit_storage[upload_unit] = effect_neutral[1].gl;
    unit_target[upload_unit] = GL_TEXTURE_2D;
}

static void effect_neutral_destroy(void)
{
    for (unsigned i = 0; i < 2; ++i) {
        if (effect_neutral[i].gl) {
            d3d_gl_forget_texture(effect_neutral[i].gl);
            glDeleteTextures(1, &effect_neutral[i].gl);
        }
    }
    memset(effect_neutral, 0, sizeof effect_neutral);
    d3d_gl_effect_reset();
    memset(effect_recoveries, 0, sizeof effect_recoveries);
    memset(effect_retries, 0, sizeof effect_retries);
}

static int effect_retry(GLenum error, int *retried, unsigned effect, const char *name)
{
    if (!error) {
        if (*retried == 1) {
            unsigned index = 0;
            while ((1u << index) != effect && index < 5) ++index;
            d3d_retry_success(&effect_cooldown[index]);
            unsigned count = ++effect_recoveries[index];
            if (count == 1 || count == 10 || count == 100)
                void_log("[gl] %s: recoveries=%u", name, count);
            *retried = 2;
        }
        return 0;
    }
    unsigned budget_index = (unsigned)__builtin_ctz(effect);
    if (*retried) {
        if (error != GL_OUT_OF_MEMORY) void_fatal("GLES %s failed after retry: %04X", name, error);
        if (!(effect_disabled & effect))
            void_log("[gl] %s: retry failed, effect cooling down", name);
        d3d_retry_failed(&effect_cooldown[budget_index]);
        effect_disabled |= effect;
        return 0;
    }

    *retried = 1;
    if (!effect_attempted && RDEV) effect_epoch = race_epoch(RDEV);
    unsigned index = 0;
    while ((1u << index) != effect && index < 5) ++index;
    unsigned count = ++effect_retries[index];
    if (count == 1 || count == 10 || count == 100)
        void_log("[gl] %s: observed error %04X (possibly earlier work); retry once, retries=%u", name, error, count);
    effect_warned |= effect;
    effect_drain("before retry");
    if (!(effect_attempted & effect)) {
        effect_attempted |= effect;
        effect_trim();
        effect_drain("after reclaim");
    }
    return 1;
}

/* Called on the render thread, where surface creation executes synchronously. */
static d3d_surface *effect_surface(d3d_device *d, const d3d_surface *source, GLenum *error)
{
    d3d_surface *s = d3d_surface_create_gpu(d, source->width, source->height, source->format,
        source->fmt->depth ? D3DUSAGE_DEPTHSTENCIL : D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT, 0);
    *error = s ? SURF_RT(s)->allocation_error : GL_OUT_OF_MEMORY;
    if (*error || !s || !s->gl) {
        if (!*error) *error = GL_OUT_OF_MEMORY;
        d3d_surface_free_gpu(s);
        return NULL;
    }
    return s;
}

/* Once per present, only disabled effects read the clock. */
static void effect_resume(void)
{
    for (unsigned left = effect_disabled; left; left &= left - 1u) {
        unsigned i = (unsigned)__builtin_ctz(left);
        if (d3d_retry_ready(&effect_cooldown[i])) effect_disabled &= ~(1u << i);
    }
}
