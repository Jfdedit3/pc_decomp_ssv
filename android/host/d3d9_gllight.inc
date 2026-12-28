/* The deferred lighting pass (pixel shader E2A98E94) reads the depth buffer it is attached to and writes back what it
 * has read. Reading needs a copy (repair_depth_feedback). In this game pixel i reads column i - 1 (c24.z = -0.5 / width,
 * seen on the phone 2026-12-23), so the new depth buffer is the old one moved by one column, the copy was stale after the pass,
 * and the next reader of depth (light volumes, soft particles) had to copy again. On a tiling GPU that second copy splits
 * the scene pass: colour and depth are stored and loaded once more, 25 MB at 1872x864.
 * Option gles-light = 1: the copy is made with that move. The lighting takes its pixel's own texel from it and draws the
 * same picture and the same depth as before; the copy then equals the depth buffer and serves every later reader.
 * Only for the draw that is proven to cover every pixel and to read with a known move (light_quad). */
/* Option gles-scene = 1: the scene's colour is kept as R11F_G11F_B10F, 4 instead of 8 bytes per pixel. The game does not
 * read its alpha in a race: the first scene_watch_frames frames of every race keep the format and only look for draws that blend with the
 * target's alpha or subtract, and for shaders other than the composite that read the scene. Such a draw switches the
 * option off for good, also later; the colour is copied back then. */
#define SCENE_DEFAULT 0
static volatile int gles_scene = -1, scene_watch_frames = 60;
static int scene_watch, scene_refused, scene_small;        /* frames still to watch; scene_at is in the small format */
static uint32_t scene_last = 0u - 1000u;                    /* frame of the last lighting pass */
static d3d_texture *scene_tex;                             /* the owner of scene_at */

/* New storage for the scene, its content copied when it is still needed. d3d_texture and its format stay as they are:
 * the game's thread reads them. */
static int scene_storage(d3d_device *d, d3d_texture *t, int small, int keep)
{
    GLuint old = t->gl, made;
    GLint held[4];
    while (glGetError() != GL_NO_ERROR) {}
    d3d_gl_upload_unit();
    glBindTexture(GL_TEXTURE_2D, old);
    for (unsigned i = 0; i < 4; ++i) glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R + i, &held[i]);
    glGenTextures(1, &made);
    glBindTexture(GL_TEXTURE_2D, made);
    glTexStorage2D(GL_TEXTURE_2D, 1, small ? GL_R11F_G11F_B10F : t->fmt->internal, (GLsizei)t->width, (GLsizei)t->height);
    for (unsigned i = 0; i < 4; ++i) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R + i, held[i]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    unit_tex[upload_unit] = 0;
    if (keep) {
        if (!read_fbo) { glGenFramebuffers(1, &read_fbo); glGenFramebuffers(1, &draw_fbo); }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, old, 0);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw_fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, made, 0);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        raster_state_valid = 0;
        glBlitFramebuffer(0, 0, (GLint)t->width, (GLint)t->height, 0, 0, (GLint)t->width, (GLint)t->height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    }
    GLenum e = glGetError();
    void_log("[light] scene %ux%u: %s%s, GL error %04X", t->width, t->height, small ? "R11F_G11F_B10F" : "RGBA16F", keep ? ", content kept" : "", e);
    if (e && small) { glDeleteTextures(1, &made); scene_refused = 1; return 0; }
    t->gl = made;
    d3d_gl_forget_texture(old);          /* also scene_at */
    glDeleteTextures(1, &old);
    scene_at = made;
    scene_tex = t;
    scene_small = small;
    d->fbo_dirty = 1;
    return 1;
}

static void scene_forget(GLuint tex)
{
    if (tex && tex == scene_at) scene_at = 0, scene_small = 0, scene_tex = NULL, scene_last = RDEV->frame - 1000u;
}

static void scene_refuse(d3d_device *d, const char *why)
{
    const uint32_t *rs = d->st.rs;
    if (!scene_refused) void_log("[light] the scene stays RGBA16F: %s (pixel shader %08X, blend %u, %u, operation %u)", why,
        d->st.ps ? shader_tag((d3d_shader *)d->st.ps) : 0, rs[19], rs[20], rs[171]);
    scene_refused = 1;
    if (scene_small) scene_storage(d, scene_tex, 0, 1);
    scene_forget(scene_at);
}

/* Every draw but the lighting, before its targets are bound. */
static void scene_before_draw(d3d_device *d)
{
    const uint32_t *rs = d->st.rs;
    if (post_name(d->rt[0]) != scene_at || !rs[27]) return;
    if (rs[171] <= 1 && rs[19] != 7 && rs[19] != 8 && rs[20] != 7 && rs[20] != 8 && rs[19] != 11) return;
    scene_refuse(d, "a draw needs the target's alpha or subtracts");
}

/* The scene is bound to a sampler. The composite takes its alpha into a picture whose alpha nobody reads. */
static void scene_before_read(d3d_device *d)
{
    d3d_shader *ps = (d3d_shader *)d->st.ps;
    if (ps && pass_kind(ps) & PASS_COMPOSITE) return;
    scene_refuse(d, "another shader reads it");
}

static void scene_before_upload(GLuint tex)
{
    if (tex && tex == scene_at) scene_refuse(RDEV, "an upload");
}

/* The lighting pass replaces every pixel of the scene (exact): the moment to change its storage. */
static void scene_format(d3d_device *d, int exact)
{
    d3d_surface *s = d->rt[0];
    d3d_texture *t = s ? s->container : NULL;
    const uint32_t *rs = d->st.rs;
    if (gles_scene < 0) {
        const char *text = getenv("SS_GLES_SCENE");
        gles_scene = text && *text ? atoi(text) != 0 : gpu_default(d, SCENE_DEFAULT);
        void_log("[light] scene format option %d", gles_scene);
    }
    if (gles_scene <= 0 && !scene_small) { scene_forget(scene_at); return; }
    if (!exact || !t || t->format != 113 || t->levels != 1 || t->target != GL_TEXTURE_2D || s->multisample || d->rt[1] || rs[27] ||
        (rs[168] & 15) != 15 || ui_surface(d, s) != s) return;
    if (scene_tex && scene_tex != t) { scene_refuse(d, "two targets are lit"); return; }
    int want = gles_scene > 0 && !scene_refused;
    static unsigned epoch;
    if (epoch != race_epoch(d) || d->frame - scene_last > 30u) scene_watch = scene_watch_frames;
    epoch = race_epoch(d);
    scene_last = d->frame;
    if (want && scene_watch > 0) {
        --scene_watch;
        if (scene_small) scene_storage(d, t, 0, 0);
        scene_at = t->gl;
        scene_tex = t;
        return;
    }
    if (want != scene_small) scene_storage(d, t, want, 0);
}

/* Without an option file: on only where it was measured and compared, a Mali GPU with a graphics quality up to `highest` and no MSAA. */
static int gpu_quality_default(const d3d_device *d, int value, int highest)
{
    const char *gpu = (const char *)glGetString(GL_RENDERER), *tier = getenv("SS_GRAPHICS_QUALITY");
    int quality = tier && tier[0] >= '0' && tier[0] <= '3' && !tier[1] ? tier[0] - '0' : (int)MEM32(0xD0B4D0);      /* the game's GfxQuality */
    int plain = d->pp[4] < 2 && !(d->ds && d->ds->multisample) && !(d->rt[0] && d->rt[0]->multisample);
    static int logged = -1;
    if (logged != (quality * 2 | plain)) {
        logged = quality * 2 | plain;
        void_log("[light] defaults for: %s, quality %d, no MSAA %d", gpu ? gpu : "no name", quality, plain);
    }
    return gpu && strstr(gpu, "Mali") && quality >= 0 && quality <= highest && plain ? value : 0;
}

static int gpu_default(const d3d_device *d, int value) { return gpu_quality_default(d, value, 0); }

/* gles-light and gles-light-early: only on the GPU where they were proved, the Mali-G76. On a Mali-G715 (Pixel 10a, quality 0, four frozen
 * frames, 2026-12-24) the picture differs from the game's order in 218 to 63216 pixels, by up to 167 levels, at edges far away; a frame
 * costs 0.9 to 1.5 million cycles more in three of them and 0.6 less in one. The cause is not known.
 * At every quality: at 2 they and what goes with them save 4 to 11 of 42 to 61 million cycles per frame, no pixel differs. At 3
 * a frame costs 88 to 119 instead of 176 to 205 million (with gles-post and gles-blur), no pixel differs either. */
static int light_default(const d3d_device *d, int value)
{
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    return gpu && strstr(gpu, "Mali-G76") ? gpu_quality_default(d, value, 3) : 0;
}

/* What quality 0 has no use for: it lights with other shaders, and has its own value of gles-post. */
static int light_medium_default(const d3d_device *d, int value)
{
    return light_default(d, value) && !gpu_default(d, value) ? value : 0;
}

/* gles-light-list: gles-light, gles-light-early and gles-light-swap work for every lighting shader, not only for the two of
 * quality 0. Off, the others are no shaders of a known kind. */
#define LIGHT_LIST_DEFAULT 1
static volatile int gles_light_list = -1;
static int light_listed(void)
{
    if (gles_light_list < 0) {
        const char *text = getenv("SS_GLES_LIGHT_LIST");
        gles_light_list = text && *text ? atoi(text) != 0 : light_medium_default(RDEV, LIGHT_LIST_DEFAULT);
        void_log("[light] all lighting shaders: option %d", gles_light_list);
    }
    return gles_light_list;
}

/* gles-light-sun: the lighting looks up the sun's shadow map eight times and multiplies the result by the light that the sun
 * gives at this angle, a texel of s4. Where that texel is 0 the shadow changes nothing: the look-ups are left out (sun_source). */
#define LIGHT_SUN_DEFAULT 1
#define LIGHT_SUN_KEY (1u << 26)
static volatile int gles_light_sun = -1;
static uint32_t sun_key(const d3d_device *d)
{
    if (!d->st.ps || !(pass_kind((d3d_shader *)d->st.ps) & PASS_SUN)) return 0;
    if (gles_light_sun < 0) {
        const char *text = getenv("SS_GLES_LIGHT_SUN");
        gles_light_sun = text && *text ? atoi(text) != 0 : light_medium_default(d, LIGHT_SUN_DEFAULT);
        void_log("[light] no shadow look-ups without sunlight: option %d", gles_light_sun);
    }
    return gles_light_sun ? LIGHT_SUN_KEY : 0;
}

/* A program could not be made: once more as the game wants it. */
static int sun_variant_failed(void)
{
    if (!sun_key(RDEV)) return 0;
    void_log("[light] the shader with fewer shadow look-ups does not work here");
    gles_light_sun = 0;
    return 1;
}

/* Target and depth buffer have one size, and the viewport is that size: pixel i is column i of both. */
static int light_whole(const d3d_device *d)
{
    extern uint32_t void_input_horizon_bits(void);
    const d3d_surface *to = d->rt[0], *z = d->ds;
    return to && z && z->width == to->width && z->height == to->height && covers_target(d, to) &&
        d->st.viewport[2] == to->width && d->st.viewport[3] == to->height && !(void_input_horizon_bits() & 0x7FFFFFFFu);
}

/* The vertex shader maps x to the right and y downwards. Culled are the clockwise triangles with mode 2, the others with
 * mode 3; every second triangle of a strip is turned round. */
static int light_culled(uint32_t mode, const int *c, int turned)
{
    if (mode < 2) return 0;
    int ax = c[0] & 1, ay = c[0] >> 1, bx = (c[1] & 1) - ax, by = (c[1] >> 1) - ay, cx = (c[2] & 1) - ax, cy = (c[2] >> 1) - ay;
    int clockwise = (bx * cy - by * cx > 0) != turned;
    return mode == 2 ? clockwise : !clockwise;
}

/* The lighting draw is the known one: vertex shader 2E50C5D6, a unit square over the whole target. Returns 0, or which
 * condition fails. */
static int light_quad(d3d_device *d, uint32_t primitive, uint32_t start_vertex, uint32_t count, int indexed, uint32_t base_vertex,
    uint32_t start_index, const void *up, uint32_t up_stride)
{
    const d3d_vertex_element *pe = find_element(d, 0, 0);
    if (!d->st.vs || !(pass_kind((d3d_shader *)d->st.vs) & PASS_LIGHT_QUAD)) return 1;
    if (!light_whole(d)) return 2;
    if (d->st.rs[15] || d->st.rs[52] || d->st.rs[152] || (d->st.rs[7] && d->st.rs[23] != 8)) return 3;      /* a pixel could be left out */
    if (!(primitive == 4 && count == 6) && !((primitive == 5 || primitive == 6) && count == 4)) return 4;
    if (!pe || pe->type < 1 || pe->type > 3 || pe->stream >= 16 || (up && indexed) || (d->st.stream_freq[0] & 0xC0000000u)) return 5;
    const uint8_t *from = up, *indices = NULL;
    uint32_t stride = up_stride, wide = 2;
    uint64_t bytes = ~0ull, at = 0;
    if (!up) {
        const d3d_buffer *vb = (const d3d_buffer *)d->st.streams[pe->stream], *ib = (const d3d_buffer *)d->st.indices;
        if (!vb || !BUF_RT(vb)->rt_shadow || (d->st.stream_freq[pe->stream] & 0xC0000000u)) return 6;
        from = (const uint8_t *)GPTR(BUF_RT(vb)->rt_shadow);
        stride = d->st.stream_stride[pe->stream];
        bytes = vb->size;
        at = d->st.stream_offset[pe->stream];
        if (indexed) {
            if (!ib || !BUF_RT(ib)->rt_shadow) return 6;
            wide = ib->format == 102 ? 4 : 2;
            if (((uint64_t)start_index + count) * wide > ib->size) return 6;
            indices = (const uint8_t *)GPTR(BUF_RT(ib)->rt_shadow) + start_index * wide;
        }
    }
    int corner[6];
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t index = start_vertex + i;
        float p[2];
        if (indices) { index = 0; memcpy(&index, indices + i * wide, wide); index += base_vertex; }
        uint64_t place = at + (uint64_t)index * stride + pe->offset;
        if (place + 8 > bytes) return 6;
        memcpy(p, from + place, 8);
        if ((p[0] != 0 && p[0] != 1) || (p[1] != 0 && p[1] != 1)) return 7;
        corner[i] = (p[0] == 1) + 2 * (p[1] == 1);
    }
    /* Two triangles with three corners each; the corners they leave out are opposite ones. */
    int second = primitive == 4 ? 3 : 1, b[3] = { corner[second], corner[second + 1], corner[second + 2] };
    if (primitive == 6) b[0] = corner[0];
    if (light_culled(d->st.rs[22], corner, 0) || light_culled(d->st.rs[22], b, primitive == 5)) return 9;
    unsigned one = 1u << corner[0] | 1u << corner[1] | 1u << corner[2], two = 1u << b[0] | 1u << b[1] | 1u << b[2];
    unsigned missed = (one ^ 15u) | (two ^ 15u);
    return __builtin_popcount(one) == 3 && __builtin_popcount(two) == 3 && (missed == 9u || missed == 6u) ? 0 : 8;
}

#define LIGHT_DEFAULT 1
/* The lighting shader writes back the depth that it has read. A shader that writes depth is tested after shading, and so is
 * everything drawn over it in the same tile: the light volumes behind the scene are shaded in full and thrown away. Here a quad
 * without colour puts the moved copy into the depth buffer first, and the lighting draws without writing depth. */
#define LIGHT_EARLY_DEFAULT 1
#define LIGHT_EARLY_KEY (1u << 28)
static volatile int gles_light_early = -1;    /* option gles-light-early */
static int light_early;                       /* the lighting draw at hand leaves the depth alone, the buffer holds it already */
static int light_swap;                        /* .. and has another depth buffer (d3d9_glswap.inc), 2: which is filled */
static GLint swap_stencil;                    /* the stencil of that buffer */
static int swap_begin(d3d_device *d);
static void swap_undo(d3d_device *d);
static int light_shifted, light_move, light_edge;     /* the lighting draw at hand: its copy, moved by light_move columns; the column that fills the gap */

/* Pixel (i, j) reads texel (i + move, j) of the depth buffer: move is 0 or -1. */
static int light_offset(const d3d_device *d)
{
    const float *c = (const float *)d->st.vs_f[24];
    const uint32_t *ss = d->st.ss[3];
    float x = c[2] * (float)d->rt[0]->width - 0.5f, y = c[3] * (float)d->rt[0]->height - 0.5f;
    if (c[0] != 1 || c[1] != 1 || ss[5] != 1 || ss[6] != 1 || !(fabsf(y) < 0.05f) || !(x > -1.05f) || !(x < 0.05f) || (x > -0.95f && x < -0.05f)) return 0;
    light_move = x < -0.5f ? -1 : 0;
    if (light_move && ss[1] != 1 && ss[1] != 3) return 0;
    light_edge = ss[1] == 1 ? (int)d->rt[0]->width - 1 : 0;       /* texel -1: wrapped or clamped */
    return 1;
}

/* Before the targets of the lighting draw are bound. */
static void light_before(d3d_device *d, uint32_t primitive, uint32_t start_vertex, uint32_t count, int indexed, uint32_t base_vertex,
    uint32_t start_index, const void *up, uint32_t up_stride)
{
    const uint32_t *rs = d->st.rs;
    const d3d_texture *z = (const d3d_texture *)d->st.textures[3];
    if (gles_light < 0) {
        const char *text = getenv("SS_GLES_LIGHT");
        gles_light = text && *text ? atoi(text) != 0 : light_default(d, LIGHT_DEFAULT);
        void_log("[light] option %d", gles_light);
    }
    light_shifted = light_swap = 0;
    int wrong = light_quad(d, primitive, start_vertex, count, indexed, base_vertex, start_index, up, up_stride), known = !wrong && light_offset(d) && !gles_srgb_legacy();      /* without sRGB variants there is no variant for the moved copy */
    static int said = -1, logged;
    if (wrong * 2 + known != said && logged < 8) {
        const float *c = (const float *)d->st.vs_f[24];
        ++logged;
        void_log("[light] lighting quad: condition %d, depth offset %s; c24 %.8g %.8g, %.4f %.4f texels, filter %u %u, address %u, tests %u %u %u %u, culling %u", wrong,
            known ? "known" : "unknown", c[0], c[1], c[2] * (float)(d->rt[0] ? d->rt[0]->width : 0), c[3] * (float)(d->rt[0] ? d->rt[0]->height : 0),
            d->st.ss[3][5], d->st.ss[3][6], d->st.ss[3][1], rs[7], rs[23], rs[15], rs[52], rs[22]);
    }
    said = wrong * 2 + known;
    scene_format(d, !wrong);
    if ((effect_disabled & EFFECT_DEPTH) || gles_light <= 0 || !known || !rs[7] || !rs[14] || !z || d->ds->container != z || d->ds->level || d->ds->multisample || d->ds->container->levels != 1) return;
    light_shifted = 1;
    depth_feedback_valid = 0;        /* a copy made earlier in the frame is not moved */
    if (gles_light_early < 0) {
        const char *text = getenv("SS_GLES_LIGHT_EARLY");
        gles_light_early = text && *text ? atoi(text) != 0 : light_default(d, LIGHT_EARLY_DEFAULT);
        void_log("[light] early depth tests: option %d", gles_light_early);
    }
    light_early = gles_light_early && (!light_move || post_ready(POST_DEPTH));
    light_swap = light_early && light_move && swap_begin(d);
    if (light_early) d->st.rs[14] = 0;
}

/* The key bits of the shader variants for the moved copy and for no depth write, d3d_gl_srgb_key. */
static uint32_t light_key(const d3d_device *d)
{
    if (!light_shifted || !d->st.ps || !(pass_kind((d3d_shader *)d->st.ps) & PASS_READS_DEPTH)) return 0;
    return (light_move && !light_swap ? 1u << 30 : 0) | (light_early ? LIGHT_EARLY_KEY : 0);
}

/* A program could not be made: once more as the game wants it. */
static int light_variant_failed(void)
{
    if (!light_shifted) return 0;
    if (light_early) RDEV->st.rs[14] = 1;
    light_early = 0;
    void_log("[light] the shader for the moved copy does not work here");
    light_shifted = 0;
    gles_light = 0;
    return 1;
}

/* The depth buffer (read framebuffer) into its copy (draw framebuffer). */
static void light_copy_depth(GLint w, GLint h)
{
    int move = light_shifted ? light_move : 0;
    glBlitFramebuffer(0, 0, w + move, h, -move, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    if (move) glBlitFramebuffer(light_edge, 0, light_edge + 1, h, 0, 0, 1, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
}

/* The pass of the lighting draw has just been opened: the depth that the lighting would write, from the moved copy. The
 * caller sets the state of the draw again; its program is bound already. covers: the draw replaces the whole colour. */
static void light_depth(const d3d_surface *z, GLuint copy, int covers)
{
    static const GLenum old[2] = { GL_DEPTH_ATTACHMENT, GL_COLOR_ATTACHMENT0 };
    GLint program = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    if (!light_swap) glInvalidateFramebuffer(GL_FRAMEBUFFER, covers ? 2 : 1, old);
    else if (covers) glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &old[1]);
    set_capability(GL_DEPTH_TEST, 1);
    set_capability(GL_STENCIL_TEST, 0);
    set_capability(GL_CULL_FACE, 0);
    set_capability(GL_BLEND, 0);
    set_capability(GL_SCISSOR_TEST, 0);
    set_capability(GL_POLYGON_OFFSET_FILL, 0);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDepthMask(GL_TRUE);
    if (light_swap) {                         /* a whole clear: nothing of the buffer is loaded */
        glStencilMask(0xFF);
        glClearDepthf(1);
        glClearStencil(swap_stencil);
        glClear(GL_DEPTH_BUFFER_BIT | (z->fmt->stencil ? GL_STENCIL_BUFFER_BIT : 0));
    }
    glDepthFunc(GL_ALWAYS);
    glViewport(0, 0, (GLsizei)z->width, (GLsizei)z->height);
    activate_unit(3);
    glBindTexture(GL_TEXTURE_2D, copy);
    unit_tex[3] = unit_storage[3] = copy;
    unit_target[3] = GL_TEXTURE_2D;
    glUseProgram(post_program[light_swap ? POST_LEFT : POST_DEPTH].gl);
    glBindVertexArray(post_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(vao);
    glUseProgram((GLuint)program);
    ++draw_calls;
}

/* After the lighting draw: it has written the depth its copy holds. */
static void light_after(d3d_device *d, int drawn)
{
    if (light_early) d->st.rs[14] = 1;
    light_early = 0;
    if (light_swap == 1) swap_undo(d);        /* the draw gave up before */
    light_swap = 0;
    if (light_shifted && drawn && d->ds && depth_feedback_source == attachment_of(d->ds).tex) depth_feedback_valid = 1;
    light_shifted = 0;
}
