/* Included by d3d9_gl.c.
 * The deferred lighting reads the depth buffer that is attached to its pass, and leaves the same depth one column further right
 * (d3d9_gllight.inc). It needed a copy of the whole depth buffer first, and the pass then loaded the depth buffer again.
 * Option gles-light-swap = 1: no copy. The pass gets a second texture as its depth buffer. The quad that wrote the depth before
 * anyway (light_depth) fills it from the depth of the G-buffer, and the lighting reads that where it is, as the game's shader does.
 * The two textures change names: the game's depth texture is the new one for every later pass. Lamps and soft particles of the
 * same pass ask for the new depth while it is attached: they read the old one a column further left (key bits 24 and 25,
 * depth_left_source). A draw that can not do that gets a copy, as without the option; when a lighting shader's passes keep on
 * having such draws, it goes back to the copy at the start.
 * The second texture's stencil is made by a clear, so the swap waits until the old one's is known to be one value: the game
 * clears it with the depth, and draws nothing into it before the lighting. */
#define LIGHT_SWAP_DEFAULT 1
static volatile int gles_light_swap = -1;
static int swap_failed;                       /* a shader that reads a column further left did not compile */
static struct { const d3d_shader *ps; unsigned misses; } swap_seen[8];      /* lighting shaders, the last one is swap_at */
static unsigned swap_at, swap_next;

static void stencil_cleared(d3d_surface *z, uint32_t value, int whole)
{
    GLuint tex = attachment_of(z).tex;
    unsigned i = 0;
    while (i < STENCILS && stencil_known[i].tex != tex) ++i;
    if (whole) {
        if (i == STENCILS) i = stencil_next++ % STENCILS;
        stencil_known[i].tex = tex;
        stencil_known[i].value = value & 255u;
    } else if (i < STENCILS && stencil_known[i].value != (value & 255u)) stencil_known[i].tex = 0;
}

static int swap_misses(const d3d_shader *ps)
{
    for (swap_at = 0; swap_at < 8; ++swap_at) if (swap_seen[swap_at].ps == ps) return (int)swap_seen[swap_at].misses;
    swap_at = swap_next++ % 8;
    swap_seen[swap_at].ps = ps;
    swap_seen[swap_at].misses = 0;
    return 0;
}

/* The lighting draw at hand (light_shifted, light_early, one column) takes the other texture. */
static int swap_begin(d3d_device *d)
{
    d3d_surface *s = d->ds;
    d3d_texture *z = s->container;
    if (gles_light_swap < 0) {
        const char *text = getenv("SS_GLES_LIGHT_SWAP");
        gles_light_swap = text && *text ? atoi(text) != 0 : light_default(d, LIGHT_SWAP_DEFAULT);
        void_log("[light] no depth copy: option %d", gles_light_swap);
    }
    if (gles_light_swap <= 0 || swap_failed || light_edge || !post_ready(POST_LEFT)) return 0;
    if (!z->gl || z->target != GL_TEXTURE_2D || z->applied_base_level || ui_surface(d, s) != s || scene_phase || scene_promoted || scene_color ||
        tracing(d) || swap_misses((const d3d_shader *)d->st.ps) >= 30) return 0;
    uint32_t samplers = srgb_pixel_samplers(d);
    if (!(samplers & 8u)) return 0;
    for (unsigned i = 0; i < 16; ++i) if (i != 3 && samplers >> i & 1u && d->st.textures[i] == (void *)z) return 0;
    unsigned known = 0;
    while (known < STENCILS && stencil_known[known].tex != z->gl) ++known;
    if (known == STENCILS && s->fmt->stencil) {
        static int said;
        if (!said++) void_log("[light] the depth copy stays: the stencil buffer is in use");
        return 0;
    }
    d3d_surface *other = depth_feedback_for(d, s);
    if (!other) return 0;
    GLuint old = z->gl;
    z->gl = other->gl;
    other->gl = old;
    depth_moved = z->gl;
    depth_feedback_source = 0;
    depth_feedback_valid = 0;
    swap_stencil = known < STENCILS ? (GLint)stencil_known[known].value : 0;
    stencil_cleared(s, (uint32_t)swap_stencil, 1);
    d->fbo_dirty = 1;
    return 1;
}

/* Nothing was drawn into the other texture yet. */
static void swap_undo(d3d_device *d)
{
    GLuint name = d->ds->container->gl;
    d->ds->container->gl = depth_feedback->gl;
    depth_feedback->gl = name;
    stencil_forget(name);
    depth_moved = 0;
    light_swap = 0;
    d->fbo_dirty = 1;
}

/* Samplers with a shader variant that reads the depth one column further left, by the number in the key. */
static const uint8_t moved_sampler[4] = { 0, 3, 12, 13 };
/* The number for the draw at hand; 0: it does not read the attached depth buffer, or in a way that has no variant. */
static uint32_t moved_read(d3d_device *d)
{
    if (!depth_moved || fb_depth.tex != depth_moved || light_swap || swap_failed || !d->st.ps) return 0;
    uint32_t samplers = srgb_pixel_samplers(d), which = 0;
    for (unsigned s = 0; s < 16; ++s) if (samplers >> s & 1u) {
        const d3d_texture *t = (const d3d_texture *)d->st.textures[s];
        if (!t || t->gl != depth_moved) continue;
        if (which || d->st.ss[s][1] != 3) return 0;                     /* clamped: the first column is there twice */
        for (unsigned i = 1; i < 4; ++i) if (moved_sampler[i] == s) which = i;
        if (!which) return 0;
    }
    return which;
}

static int swap_variant_failed(void)
{
    d3d_device *d = RDEV;
    if (light_swap) {
        swap_undo(d);
        gl_targets targets = draw_targets(d);
        bind_draw_targets(d, &targets);
    } else if (!moved_read(d)) return 0;
    void_log("[light] a shader without the depth copy does not work here");
    swap_failed = 1;
    return 1;
}

/* These units sample the attached depth buffer, which is depth_feedback one column further right. 0: a copy is needed. */
static int swap_read(d3d_device *d, const gl_targets *targets, uint32_t slots)
{
    uint32_t which = moved_read(d);
    if (!light_swap && (!which || slots != 1u << moved_sampler[which])) {
        static unsigned said;
        if (said < 8) {
            ++said;
            void_log("[light] depth copy after all: pixel shader %08X, samplers %X", d->st.ps ? shader_tag((d3d_shader *)d->st.ps) : 0, slots);
        }
        ++swap_seen[swap_at].misses;
        depth_moved = 0;
        return 0;
    }
    for (unsigned slot = 0; slot < 16; ++slot) if (slots & (1u << slot)) {
        activate_unit(slot);
        glBindTexture(GL_TEXTURE_2D, depth_feedback->gl);
        unit_tex[slot] = unit_storage[slot] = depth_feedback->gl;
        unit_target[slot] = GL_TEXTURE_2D;
    }
    if (light_swap) {
        light_depth(targets->depth, depth_feedback->gl, light_covers);
        light_swap = 2;
        light_covers *= 2;
        raster_state_valid = 0;
        uint32_t viewport[4];
        ui_rect(d, d->st.viewport, viewport);
        apply_draw_state(d, targets->depth, viewport);
    }
    return 1;
}
