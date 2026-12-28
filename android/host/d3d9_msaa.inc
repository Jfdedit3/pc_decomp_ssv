/* copied from crashday/android/host/d3d9_msaa.inc 2026-12-05, adapted for split_second_pc */
/* Core GLES MSAA: resolve before reads, scaling and the window's vertical flip. */
static uint32_t multisample_masks[256];
static d3d_surface *multisample_resolved[2], *multisample_scene_resolved[2];
static d3d_surface *multisample_discarded[2];

static void multisample_written(d3d_surface *s)
{
    if (!s) return;
    for (int i = 0; i < 2; ++i) if (multisample_discarded[i] == s) multisample_discarded[i] = NULL;
}
static GLuint multisample_read_fbo, multisample_draw_fbo;
static GLuint multisample_copy_program, multisample_copy_vao, multisample_copy_samplers[2];

static int gles_invalidate = 1, gles_fuse_promo = 0, promotion_discard;
static GLuint promotion_fbos[2], promotion_program;
static GLint promotion_images[2];

static void promotion_config(void)
{
    static int configured;
    if (configured) return;
    configured = 1;
    const char *invalidate = getenv("CRASHDAY_GLES_INVALIDATE");
    const char *fuse = getenv("CRASHDAY_GLES_FUSE_PROMO");
    gles_invalidate = !invalidate || strcmp(invalidate, "0");
    gles_fuse_promo = fuse && strcmp(fuse, "0");
    void_log("[gl] invalidate: %s", gles_invalidate ? "on" : "off");
    void_log("[gl] fused promotion: %s", gles_fuse_promo ? "on" : "off");
    const char *alpha = getenv("CRASHDAY_GLES_FF_ALPHA");
    void_log("[gl] ff alpha specialization: %s", !alpha || strcmp(alpha, "0") ? "on" : "off");
}

static void promotion_invalidate(GLenum target, int color, const d3d_surface *depth)
{
    GLenum attachments[3];
    int n = 0;
    if (color) attachments[n++] = GL_COLOR_ATTACHMENT0;
    if (depth) {
        attachments[n++] = GL_DEPTH_ATTACHMENT;
        if (depth->fmt->stencil && !gl_stencil_used) attachments[n++] = GL_STENCIL_ATTACHMENT;
    }
    if (gles_invalidate && n) glInvalidateFramebuffer(target, n, attachments);
}

/* The resolve-only hint belongs to the full presentation surface ABI. Core
 * GLES consumers without that ABI retain the explicit resolve implementation. */
#ifdef D3DUSAGE_RESOLVE_ONLY
/* Restrict implicit samples to discard presentation surfaces. User-created MSAA
 * targets keep their sample storage, including depth used by StretchRect. The
 * original EXT (without _2) only supports COLOR_ATTACHMENT0. */
int d3d_gl_msrtt_create(d3d_surface *s)
{
    if (!s->multisample) return 0;
    /* Color and depth are one allocation policy. Core multisample depth cannot
     * share an EXT implicit framebuffer. Persistent depth (including promotion
     * copies) must keep its core storage, so its color must keep core storage too.
     * Only the currently supported automatic 4x D24X8 has the transient hint. */
    int transient_pair = s->dev && (!s->dev->pp[9] ||
        ((s->dev->pp[11] & 2u) && s->dev->pp[4] == 4 && s->dev->pp[10] == 77));
    int use = msrtt_max_samples >= (GLint)s->multisample && s->resolve_only && transient_pair;
    if (!use) return 0;
    if (s->fmt->depth) {
        glGenRenderbuffers(1, &s->gl);
        glBindRenderbuffer(GL_RENDERBUFFER, s->gl);
        msrtt_storage(GL_RENDERBUFFER, (GLsizei)s->multisample, s->fmt->internal,
            (GLsizei)s->width, (GLsizei)s->height);
        GLint samples = 0;
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES_EXT, &samples);
        if (glGetError() || samples != (GLint)s->multisample) {
            glDeleteRenderbuffers(1, &s->gl); s->gl = 0;
            return 0;
        }
    } else {
        glGenTextures(1, &s->gl);
        d3d_gl_upload_unit();
        glBindTexture(GL_TEXTURE_2D, s->gl);
        glTexStorage2D(GL_TEXTURE_2D, 1, s->fmt->internal, (GLsizei)s->width, (GLsizei)s->height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (s->format == 22) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
        if (glGetError()) { glDeleteTextures(1, &s->gl); s->gl = 0; return 0; }
        /* Probe the actual texture sample count: EXT may round requests up,
         * and its supported texture formats need not match core renderbuffers. */
        GLint saved_read, saved_draw, samples = 0;
        GLuint probe;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &saved_read);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &saved_draw);
        glGenFramebuffers(1, &probe);
        glBindFramebuffer(GL_FRAMEBUFFER, probe);
        msrtt_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->gl, 0, (GLsizei)s->multisample);
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
            GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_SAMPLES_EXT, &samples);
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        GLenum error = glGetError();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)saved_read);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)saved_draw);
        glDeleteFramebuffers(1, &probe);
        if (error || status != GL_FRAMEBUFFER_COMPLETE || samples != (GLint)s->multisample) {
            glDeleteTextures(1, &s->gl); s->gl = 0;
            return 0;
        }
    }
    s->msrtt = 1;
    return 1;
}

#endif

static void find_multisample_modes(void)
{
    memset(multisample_masks, 0, sizeof multisample_masks);
    for (uint32_t format = 0; format < 256; ++format) {
        const d3d_format *f = d3d_format_find(format);
        if (!f || !f->internal || (!f->render_target && !f->depth) || f->block_bytes || (f->stencil && format != 77)) continue;
        GLint count = 0, samples[32];
        glGetInternalformativ(GL_RENDERBUFFER, f->internal, GL_NUM_SAMPLE_COUNTS, 1, &count);
        if (glGetError() || count < 1) continue;
        if (count > 32) count = 32;
        glGetInternalformativ(GL_RENDERBUFFER, f->internal, GL_SAMPLES, count, samples);
        if (glGetError()) continue;
        for (int i = 0; i < count; ++i)
            if (samples[i] >= 2 && samples[i] <= 16) multisample_masks[format] |= 1u << samples[i];
    }
    void_log("[msaa] sample masks: color X8R8G8B8=%08X, depth D24X8=%08X, D16=%08X",
        multisample_masks[22], multisample_masks[77], multisample_masks[80]);
}

static void d3d_msaa_prefill(void)
{
    multisample_masks[21] |= (1u << 2) | (1u << 4);
    multisample_masks[22] |= (1u << 2) | (1u << 4);
    multisample_masks[77] |= (1u << 2) | (1u << 4);
    multisample_masks[80] |= (1u << 2) | (1u << 4);
}

int d3d_gl_supports_samples(uint32_t format, uint32_t samples)
{
    if (!samples) return d3d_format_find(format) != NULL;
    /* shortcut: stencil copies need stencil export; D24X8's packed backing has no D3D stencil data to copy. */
    return format < 256 && samples >= 2 && samples <= 16 && (multisample_masks[format] & (1u << samples)) != 0;
}

static void multisample_framebuffers(void)
{
    if (!multisample_read_fbo) {
        glGenFramebuffers(1, &multisample_read_fbo);
        glGenFramebuffers(1, &multisample_draw_fbo);
    }
}

static d3d_surface *multisample_resolve(d3d_surface *source, int texture_required)
{
    if (!source || (!source->multisample && !(texture_required && source->container))) return source;
    /* Sampling or attaching the texture for reads triggers the implicit resolve. */
#ifdef D3DUSAGE_RESOLVE_ONLY
    if (source->msrtt && !source->fmt->depth) {
        /* Finish the draw attachment before using the same texture through a
         * single-sample read FBO. Preserve both bindings: attach_read can run
         * after the caller has already selected its blit destination. */
        GLint saved_read, saved_draw;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &saved_read);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &saved_draw);
        if (RDEV) release_draw_color(RDEV, source);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)saved_read);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)saved_draw);
        return source;
    }
#endif
    int depth = source->fmt->depth;
    int scene = source == scene_color || source == scene_depth;
    d3d_surface **slot = scene ? &multisample_scene_resolved[depth != 0] : &multisample_resolved[depth != 0];
    /* Other reads, including present, must not evict a discarded scene's last resolve. */
    unsigned effect = depth ? EFFECT_RESOLVE_DEPTH : EFFECT_RESOLVE_COLOR;
    if (effect_disabled & effect) return &effect_neutral[depth != 0];
    if (scene && multisample_discarded[depth != 0] == source && *slot) return *slot;
    int retried = 0;
    GLenum error = GL_NO_ERROR;
    if (!*slot || (*slot)->width != source->width || (*slot)->height != source->height || (*slot)->format != source->format) {
        d3d_surface_free_gpu(*slot);
        *slot = NULL;
        do { *slot = effect_surface(source->dev, source, &error); }
        while (effect_retry(error, &retried, effect, "MSAA resolve allocation"));
        if (!*slot) return &effect_neutral[depth != 0];
    }
    multisample_framebuffers();
    GLenum point = depth ? depth_attachment(source) : GL_COLOR_ATTACHMENT0;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, multisample_read_fbo);
    attach(GL_READ_FRAMEBUFFER, point, source);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, multisample_draw_fbo);
    attach(GL_DRAW_FRAMEBUFFER, point, *slot);
retry_resolve_framebuffer:
    if (glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
        glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        error = glGetError();
        if (error == GL_OUT_OF_MEMORY) {
            if (effect_retry(error, &retried, effect, "MSAA resolve framebuffer")) goto retry_resolve_framebuffer;
            goto resolve_done;
        }
        void_fatal("Incomplete MSAA resolve framebuffer");
    }
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    do {
        glBlitFramebuffer(0, 0, (GLint)source->width, (GLint)source->height, 0, 0, (GLint)source->width, (GLint)source->height,
            depth ? GL_DEPTH_BUFFER_BIT : GL_COLOR_BUFFER_BIT, GL_NEAREST);
        error = glGetError();
    } while (effect_retry(error, &retried, effect, "MSAA resolve"));
    /* Full scene promotion is the last read before the next scene clear. */
    if (!error && gles_invalidate && promotion_discard && scene) {
        promotion_invalidate(GL_READ_FRAMEBUFFER, !depth, depth ? source : NULL);
        multisample_discarded[depth != 0] = source;
    }
resolve_done:
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    raster_state_valid = 0;
    if (RDEV) RDEV->fbo_dirty = 1;
    return error ? &effect_neutral[depth != 0] : *slot;
}

static void attach_read(GLenum point, d3d_surface *source)
{
    source = multisample_resolve(source, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo);
    attach(GL_READ_FRAMEBUFFER, point, source);
}

static GLuint multisample_shader(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        void_fatal("MSAA copy shader failed: %s", log);
    }
    return shader;
}

static void multisample_copy_init(void)
{
    if (multisample_copy_program) return;
    const char *vertex = "#version 300 es\nprecision highp float;uniform vec4 rect;out vec2 uv;"
        "void main(){vec2 p=vec2(float(gl_VertexID&1),float(gl_VertexID>>1));"
        "gl_Position=vec4(p*2.-1.,0.,1.);uv=mix(rect.xy,rect.zw,p);}";
    const char *fragment = "#version 300 es\nprecision highp float;uniform sampler2D image;uniform bool depth;"
        "in vec2 uv;out vec4 color;void main(){vec4 p=texture(image,uv);color=p;gl_FragDepth=depth?p.r:0.;}";
    GLuint vs = multisample_shader(GL_VERTEX_SHADER, vertex), ps = multisample_shader(GL_FRAGMENT_SHADER, fragment);
    multisample_copy_program = glCreateProgram();
    glAttachShader(multisample_copy_program, vs);
    glAttachShader(multisample_copy_program, ps);
    glLinkProgram(multisample_copy_program);
    glDeleteShader(vs); glDeleteShader(ps);
    GLint ok = 0;
    glGetProgramiv(multisample_copy_program, GL_LINK_STATUS, &ok);
    if (!ok) void_fatal("MSAA copy program link failed");
    glGenVertexArrays(1, &multisample_copy_vao);
    glGenSamplers(2, multisample_copy_samplers);
    for (int i = 0; i < 2; ++i) {
        glSamplerParameteri(multisample_copy_samplers[i], GL_TEXTURE_MIN_FILTER, i ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(multisample_copy_samplers[i], GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(multisample_copy_samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(multisample_copy_samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
}

/* Keep the fallback resolve FBOs independent of the paired attachments. */
static int promotion_init(void)
{
    if (promotion_program) return 1;
    static int failed;
    if (failed) return 0;
    const char *sources[2] = {
        "#version 300 es\nprecision highp float;out highp vec2 uv;"
        "void main(){uv=vec2(float(gl_VertexID&1),float(gl_VertexID>>1));"
        "gl_Position=vec4(uv*2.-1.,0.,1.);}",
        "#version 300 es\nprecision highp float;precision highp sampler2D;"
        "uniform sampler2D image_color,image_depth;in highp vec2 uv;out vec4 color;"
        "void main(){color=texture(image_color,uv);gl_FragDepth=texture(image_depth,uv).r;}"
    };
    GLuint shaders[2] = {0, 0}, program = glCreateProgram();
    GLint ok = program != 0;
    for (int i = 0; i < 2 && ok; ++i) {
        shaders[i] = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shaders[i], 1, &sources[i], NULL);
        glCompileShader(shaders[i]);
        glGetShaderiv(shaders[i], GL_COMPILE_STATUS, &ok);
        if (ok) glAttachShader(program, shaders[i]);
    }
    if (ok) { glLinkProgram(program); glGetProgramiv(program, GL_LINK_STATUS, &ok); }
    for (int i = 0; i < 2; ++i) if (shaders[i]) glDeleteShader(shaders[i]);
    if (!ok) {
        if (program) glDeleteProgram(program);
        failed = 1;
        void_log("[gl] fused promotion fallback: shader");
        return 0;
    }
    promotion_program = program;
    promotion_images[0] = glGetUniformLocation(program, "image_color");
    promotion_images[1] = glGetUniformLocation(program, "image_depth");
    glGenFramebuffers(2, promotion_fbos);
    multisample_copy_init();
    return 1;
}

static int promotion_pair(d3d_device *d)
{
    d3d_surface *c = scene_color, *z = scene_depth;
    d3d_surface *b = d->backbuffer, *a = d->auto_depth;
    return c && z && b && a && d->rt[0] == b && d->ds == a &&
        !d->rt[1] && !d->rt[2] && !d->rt[3] &&
        c->width == z->width && c->height == z->height &&
        b->width == a->width && b->height == a->height &&
        c->multisample && c->multisample == z->multisample && b->multisample == a->multisample &&
        !c->msrtt && !z->msrtt && !b->msrtt && !a->msrtt &&
        !(z->fmt->stencil && gl_stencil_used);
}

static void promotion_attach(GLenum target, GLenum point, d3d_surface *s)
{
    /* attach() deliberately removes other scratch attachments; this FBO is paired. */
    if (s->multisample) glFramebufferRenderbuffer(target, point, GL_RENDERBUFFER, s->gl);
    else glFramebufferTexture2D(target, point, GL_TEXTURE_2D, s->gl, 0);
}

static int promotion_fused(d3d_device *d)
{
    if ((effect_disabled & EFFECT_PROMOTION) || !gles_fuse_promo || !promotion_pair(d)) return 0;
    /* A partially refreshed pair must reuse its discarded half through the separate path. */
    if (multisample_discarded[0] == scene_color || multisample_discarded[1] == scene_depth) return 0;
    if (!promotion_init()) return 0;
    d3d_surface *sources[2] = {scene_color, scene_depth};
    for (int i = 0; i < 2; ++i) {
        d3d_surface *source = sources[i], **slot = &multisample_scene_resolved[i];
        if (!*slot || (*slot)->width != source->width || (*slot)->height != source->height ||
            (*slot)->format != source->format) {
            d3d_surface_free_gpu(*slot);
            *slot = NULL;
            GLenum error;
            int retried = 0;
            do { *slot = effect_surface(source->dev, source, &error); }
            while (effect_retry(error, &retried, EFFECT_PROMOTION, "fused resolve allocation"));
            if (!*slot) return 0;
        }
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, promotion_fbos[0]);
    promotion_attach(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, sources[0]);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
    promotion_attach(GL_READ_FRAMEBUFFER, depth_attachment(sources[1]), sources[1]);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, promotion_fbos[1]);
    promotion_attach(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, multisample_scene_resolved[0]);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
    promotion_attach(GL_DRAW_FRAMEBUFFER, depth_attachment(sources[1]), multisample_scene_resolved[1]);
    GLenum buffer = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &buffer);
    if (glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
        glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        d->fbo_dirty = 1;
        return 0;
    }
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    /* Both resolves use the same nearest/sample selection as the separate path. */
    int retried = 0;
    GLenum error;
    do {
        glBlitFramebuffer(0, 0, scene_color->width, scene_color->height,
            0, 0, scene_color->width, scene_color->height, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        error = glGetError();
    } while (effect_retry(error, &retried, EFFECT_PROMOTION, "fused resolve"));
    if (error) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        d->fbo_dirty = 1;
        raster_state_valid = 0;
        return 0;
    }
    if (gles_invalidate && promotion_discard) {
        promotion_invalidate(GL_READ_FRAMEBUFFER, 1, scene_depth);
        multisample_discarded[0] = scene_color;
        multisample_discarded[1] = scene_depth;
    }
    d->fbo_dirty = 1;
    d3d_gl_bind_targets(d);
    promotion_invalidate(GL_FRAMEBUFFER, 1, d->auto_depth);
    glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_POLYGON_OFFSET_FILL); glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE); glDisable(GL_SAMPLE_COVERAGE);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE);
    glViewport(0, 0, d->backbuffer->width, d->backbuffer->height);
    glUseProgram(promotion_program);
    for (int i = 0; i < 2; ++i) {
        GLuint unit = upload_unit - i;
        glActiveTexture(GL_TEXTURE0 + unit);
        active_unit = (int)unit;
        glBindTexture(GL_TEXTURE_2D, multisample_scene_resolved[i]->gl);
        glBindSampler(unit, multisample_copy_samplers[i ? 0 : 1]);
        unit_tex[unit] = multisample_scene_resolved[i]->gl;
        unit_target[unit] = GL_TEXTURE_2D;
        unit_sampler[unit] = multisample_copy_samplers[i ? 0 : 1];
        glUniform1i(promotion_images[i], unit);
    }
    glBindVertexArray(multisample_copy_vao);
    do {
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        error = glGetError();
    } while (effect_retry(error, &retried, EFFECT_PROMOTION, "fused promotion"));
    glBindVertexArray(vao);
    /* The next draw restores raster state and its own program; keep the UI FBO. */
    extern void d3d_shader_forget_current(void);
    d3d_shader_forget_current();
    raster_state_valid = 0;
    return error == GL_NO_ERROR;
}

#ifdef D3DUSAGE_RESOLVE_ONLY
static int msrtt_fallback(d3d_surface *s);
#endif

/* GLES cannot blit into a multisampled framebuffer; copy into all samples with a quad. */
static void multisample_copy(d3d_surface *source, const uint32_t *sr, d3d_surface *target, const uint32_t *dr, uint32_t filter)
{
    source = multisample_resolve(source, 1);
    if (source == &effect_neutral[0] || source == &effect_neutral[1] || (effect_disabled & EFFECT_MSAA_COPY)) return;
    multisample_copy_init();
    multisample_framebuffers();
    int depth = target->fmt->depth;
    GLint program, vertex_array, active, texture, sampler, viewport[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertex_array);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glActiveTexture(GL_TEXTURE0 + upload_unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    glGetIntegerv(GL_SAMPLER_BINDING, &sampler);
    glBindTexture(GL_TEXTURE_2D, source->gl);
    glBindSampler(upload_unit, multisample_copy_samplers[!depth && filter >= 2]);
    int slot = -1;
    int retried = 0;
    GLenum error;
    if (RDEV) {
        if (depth) slot = ui_surface(RDEV, RDEV->ds) == target ? 4 : -1;
        else for (int i = 0; i < 4; ++i) if (ui_surface(RDEV, RDEV->rt[i]) == target) slot = i;
    }
retry_copy_target:
    if (slot >= 0) {
        gl_targets targets = draw_targets(RDEV);
        bind_draw_targets_mode(RDEV, &targets, depth);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        GLenum buffer = depth ? GL_NONE : GL_COLOR_ATTACHMENT0 + (GLenum)slot;
        glDrawBuffers(1, &buffer);
        fb_buf_count = -1;
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, multisample_draw_fbo);
        attach(GL_FRAMEBUFFER, depth ? depth_attachment(target) : GL_COLOR_ATTACHMENT0, target);
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        error = glGetError();
        if (error == GL_OUT_OF_MEMORY) {
            if (effect_retry(error, &retried, EFFECT_MSAA_COPY, "MSAA copy framebuffer")) goto retry_copy_target;
            goto copy_restore;
        }
#ifdef D3DUSAGE_RESOLVE_ONLY
        if (target->msrtt) {
            while (glGetError() != GL_NO_ERROR) {}
            if (!msrtt_fallback(target)) goto copy_restore;
            goto retry_copy_target;
        }
#endif
        void_fatal("Incomplete MSAA copy framebuffer");
    }
    glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
    glDisable(GL_POLYGON_OFFSET_FILL); glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE); glDisable(GL_SAMPLE_COVERAGE);
    if (depth) { glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(depth ? GL_TRUE : GL_FALSE);
    glColorMask(!depth, !depth, !depth, !depth);
    GLint x0 = (GLint)dr[0], y0 = (GLint)dr[1], x1 = (GLint)dr[2], y1 = (GLint)dr[3];
    GLfloat u0 = (GLfloat)(int32_t)sr[0] / source->width, v0 = (GLfloat)(int32_t)sr[1] / source->height;
    GLfloat u1 = (GLfloat)(int32_t)sr[2] / source->width, v1 = (GLfloat)(int32_t)sr[3] / source->height;
    if (x1 < x0) { GLfloat t = u0; u0 = u1; u1 = t; }
    if (y1 < y0) { GLfloat t = v0; v0 = v1; v1 = t; }
    glViewport(x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, abs(x1 - x0), abs(y1 - y0));
    glUseProgram(multisample_copy_program);
    glUniform1i(glGetUniformLocation(multisample_copy_program, "image"), (GLint)upload_unit);
    glUniform1i(glGetUniformLocation(multisample_copy_program, "depth"), depth);
    glUniform4f(glGetUniformLocation(multisample_copy_program, "rect"), u0, v0, u1, v1);
    glBindVertexArray(multisample_copy_vao);
    if (effect_disabled & EFFECT_MSAA_COPY) error = GL_OUT_OF_MEMORY;
    else do {
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        error = glGetError();
    } while (effect_retry(error, &retried, EFFECT_MSAA_COPY, "MSAA copy"));
copy_restore:
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glBindSampler(upload_unit, (GLuint)sampler);
    glActiveTexture((GLenum)active);
    glUseProgram((GLuint)program);
    glBindVertexArray((GLuint)vertex_array);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    raster_state_valid = 0;
    if (RDEV) RDEV->fbo_dirty = 1;
}

#ifdef D3DUSAGE_RESOLVE_ONLY
static int msrtt_fallback(d3d_surface *s)
{
    if (!s || !s->msrtt) return 0;
    if (effect_disabled & EFFECT_MSAA_COPY) return 0;
    static int warned;
    if (!warned++) void_log("[gl] MSAA: incomplete/incompatible EXT framebuffer; falling back to core resolve path");
    GLuint old = s->gl, replacement = 0;
    glGenRenderbuffers(1, &replacement);
    glBindRenderbuffer(GL_RENDERBUFFER, replacement);
    int retried = 0;
    GLenum error;
    do {
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, (GLsizei)s->multisample,
            s->fmt->internal, (GLsizei)s->width, (GLsizei)s->height);
        error = glGetError();
    } while (effect_retry(error, &retried, EFFECT_MSAA_COPY, "core MSAA fallback storage"));
    if (error) { glDeleteRenderbuffers(1, &replacement); return 0; }
    s->msrtt = 0;
    s->gl = replacement;
    d3d_gl_forget_texture(old);
    if (RDEV) RDEV->fbo_dirty = 1;
    if (s->fmt->depth) {
        /* Transient EXT depth has no preserved samples after the failed pass. */
        glDeleteRenderbuffers(1, &old);
        multisample_framebuffers();
        glBindFramebuffer(GL_FRAMEBUFFER, multisample_draw_fbo);
        attach(GL_FRAMEBUFFER, depth_attachment(s), s);
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glStencilMask(0xFF);
        glClearDepthf(1.0f);
        glClearStencil(0);
        glClear(GL_DEPTH_BUFFER_BIT | (s->fmt->stencil ? GL_STENCIL_BUFFER_BIT : 0));
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        raster_state_valid = 0;
    } else {
        d3d_surface resolved = *s;
        resolved.gl = old;
        resolved.multisample = 0;
        uint32_t rect[4] = {0, 0, s->width, s->height};
        multisample_copy(&resolved, rect, s, rect, 1);
        glDeleteTextures(1, &old);
    }
    return 1;
}
#endif

static void multisample_destroy(void)
{
    if (promotion_program) glDeleteProgram(promotion_program);
    glDeleteFramebuffers(2, promotion_fbos);
    promotion_program = 0;
    memset(promotion_fbos, 0, sizeof promotion_fbos);
    for (int i = 0; i < 2; ++i) {
        d3d_surface_free_gpu(multisample_resolved[i]); multisample_resolved[i] = NULL;
        d3d_surface_free_gpu(multisample_scene_resolved[i]); multisample_scene_resolved[i] = NULL;
        multisample_discarded[i] = NULL;
    }
    if (multisample_read_fbo) glDeleteFramebuffers(1, &multisample_read_fbo);
    if (multisample_draw_fbo) glDeleteFramebuffers(1, &multisample_draw_fbo);
    if (multisample_copy_program) glDeleteProgram(multisample_copy_program);
    if (multisample_copy_vao) glDeleteVertexArrays(1, &multisample_copy_vao);
    if (multisample_copy_samplers[0]) glDeleteSamplers(2, multisample_copy_samplers);
    multisample_read_fbo = multisample_draw_fbo = multisample_copy_program = multisample_copy_vao = 0;
    memset(multisample_copy_samplers, 0, sizeof multisample_copy_samplers);
}
