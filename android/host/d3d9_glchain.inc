/* The game's local exposure blurs a 16x16 R32F picture with 16 full-screen draws that read one texture and write the
 * other in turn (shader 6B499F88: 13 taps, whole-texel steps, clamped, point sampled). Each draw is a render pass of
 * its own; on a Mali-G76 the 16 passes cost about 3 million CPU cycles per frame, one twentieth of the whole game.
 * Here such draws are only noted, and one compute dispatch does the additions in the same order in shared memory. It
 * leaves in both textures what the last two draws would have left. The noted draws are carried out before the render
 * thread runs anything that is not a state change or the next draw of the chain (d3d9_thread.c).
 * The first chains are drawn as well and compared bit by bit; one difference, or anything missing, and the draws stay.
 * Newer Mali GPUs always draw (chain_deadlocks).
 * Userdata option gl-chain: 0 = always draw, 1 = dispatch, default on all other GPUs; tests: 2 = draw every chain and compare the dispatch with it,
 * 3 = dispatch every chain in place and compare it with a dispatch on copies. */
#define CHAIN_SIZE 16
#define CHAIN_TAPS 13
#define CHAIN_MAX 16
#define CHAIN_CHECKS 2             /* chains compared before the draws are left out */
static const char *const chain_source =
    "#version 310 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(local_size_x = 16, local_size_y = 8) in;\n"      /* 128 invocations are guaranteed: two texels each */
    "layout(r32f, binding = 0) uniform highp image2D first;\n"
    "layout(r32f, binding = 1) writeonly uniform highp image2D second;\n"
    "uniform vec4 taps[208];\n"
    "uniform int passes;\n"
    "shared float a[256];\n"
    "shared float b[256];\n"
    "float at_a(ivec2 p) { p = clamp(p, ivec2(0), ivec2(15)); return a[p.y * 16 + p.x]; }\n"
    "float at_b(ivec2 p) { p = clamp(p, ivec2(0), ivec2(15)); return b[p.y * 16 + p.x]; }\n"
    "void main()\n"
    "{\n"
    "    ivec2 p = ivec2(gl_LocalInvocationID.xy), q = p + ivec2(0, 8);\n"
    "    int me = p.y * 16 + p.x, below = me + 128;\n"
    "    a[me] = imageLoad(first, p).x;\n"
    "    a[below] = imageLoad(first, q).x;\n"
    "    barrier();\n"
    "    for (int i = 0; i < passes; i += 2) {\n"
    "        int k = i * 13;\n"
    "        vec4 t = taps[k + 1];\n"                        /* the shader starts with its second tap */
    "        float r = at_a(p + ivec2(t.xy)) * t.z, s = at_a(q + ivec2(t.xy)) * t.z;\n"
    "        t = taps[k];\n"
    "        r = (at_a(p + ivec2(t.xy)) * t.z) + r;\n"
    "        s = (at_a(q + ivec2(t.xy)) * t.z) + s;\n"
    "        for (int j = 2; j < 13; ++j) {\n"
    "            t = taps[k + j];\n"
    "            r = (at_a(p + ivec2(t.xy)) * t.z) + r;\n"
    "            s = (at_a(q + ivec2(t.xy)) * t.z) + s;\n"
    "        }\n"
    "        b[me] = r;\n"
    "        b[below] = s;\n"
    "        barrier();\n"
    "        if (i + 1 < passes) {\n"
    "            k += 13;\n"
    "            t = taps[k + 1];\n"
    "            r = at_b(p + ivec2(t.xy)) * t.z;\n"
    "            s = at_b(q + ivec2(t.xy)) * t.z;\n"
    "            t = taps[k];\n"
    "            r = (at_b(p + ivec2(t.xy)) * t.z) + r;\n"
    "            s = (at_b(q + ivec2(t.xy)) * t.z) + s;\n"
    "            for (int j = 2; j < 13; ++j) {\n"
    "                t = taps[k + j];\n"
    "                r = (at_b(p + ivec2(t.xy)) * t.z) + r;\n"
    "                s = (at_b(q + ivec2(t.xy)) * t.z) + s;\n"
    "            }\n"
    "            a[me] = r;\n"
    "            a[below] = s;\n"
    "            barrier();\n"
    "        }\n"
    "    }\n"
    "    imageStore(first, p, vec4(a[me], 1.0, 1.0, 1.0));\n"
    "    imageStore(first, q, vec4(a[below], 1.0, 1.0, 1.0));\n"
    "    imageStore(second, p, vec4(b[me], 1.0, 1.0, 1.0));\n"
    "    imageStore(second, q, vec4(b[below], 1.0, 1.0, 1.0));\n"
    "}\n";

int d3d_gl_chain_held;             /* noted draws; the render thread asks before every record */
int d3d_gl_query_open;             /* an occlusion query counts samples (d3d9_resource.c) */
void d3d_shader_forget_current(void);
static int chain_option = -1, chain_state;   /* state: 0 untried, 1..CHAIN_CHECKS comparing, 100 on, -1 off */
static GLuint chain_program, chain_fb, chain_copy[2], chain_tex[2];
static GLint chain_taps_at, chain_passes_at;
static float chain_taps[CHAIN_MAX][CHAIN_TAPS][4], chain_taps_held[CHAIN_MAX][CHAIN_TAPS][4];
static int chain_passes_held;
static unsigned chain_count, chain_draws, chain_compared, chain_differs;

static void chain_release(void)
{
    d3d_gl_chain_held = 0;
    if (chain_program) glDeleteProgram(chain_program);
    if (chain_fb) glDeleteFramebuffers(1, &chain_fb);
    if (chain_copy[0]) glDeleteTextures(2, chain_copy);
    chain_program = chain_fb = chain_copy[0] = chain_copy[1] = 0;
    chain_passes_held = 0;
    if (chain_state > 0) chain_state = 0;
}

/* Mali GPUs with a command stream frontend (three-digit models from G310 on, Mali-G1) have a queue each for vertex, fragment
 * and compute work, and the driver orders them with waits. A Mali-G715 (driver r56p1) froze for good with this dispatch between
 * two render passes, mostly in a frame that also updates textures: in 18 of 26 runs over camera cuts and the pause menu, in none
 * of 6 with the draws (144 pauses). The kernel's dump is the same each time: the vertex and the compute queue wait for the fragment queue,
 * which has stopped, no shader runs and no fence comes. These GPUs have enough speed for the 16 draws. */
static int chain_deadlocks(void)
{
    const char *gpu = (const char *)glGetString(GL_RENDERER), *model = gpu ? strstr(gpu, "Mali-G") : NULL;
    if (model) model += strlen("Mali-G");
    else if (gpu && (model = strstr(gpu, "Immortalis-G"))) model += strlen("Immortalis-G");
    if (!model) return 0;
    int number = atoi(model);
    return number < 30 || number > 99;             /* G31 to G78 take whole jobs instead of queues */
}

static int chain_ready(void)
{
    if (chain_option < 0) {
        const char *text = getenv("SS_GL_CHAIN");
        chain_option = text && *text ? atoi(text) & 3 : !chain_deadlocks();
        if (!chain_option) { chain_state = -1; void_log("[gl] blur chain: off, drawing"); }
    }
    if (chain_state) return chain_state > 0;
    chain_state = -1;
    GLint major = 0, minor = 0, invocations = 0, shared = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major < 3 || (major == 3 && minor < 2)) return 0;     /* compute and glCopyImageSubData */
    glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &invocations);
    glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &shared);
    if (invocations < 128 || shared < 2048) return 0;
    while (glGetError() != GL_NO_ERROR) {}
    uint64_t start = void_perf_now_ns();
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &chain_source, NULL);
    glCompileShader(shader);
    chain_program = glCreateProgram();
    glAttachShader(chain_program, shader);
    glLinkProgram(chain_program);
    glDeleteShader(shader);
    GLint linked = 0;
    glGetProgramiv(chain_program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char text[400] = "";
        glGetProgramInfoLog(chain_program, sizeof text, NULL, text);
        void_log("[gl] blur chain: no compute program, drawing: %s", text);
        chain_release();
        chain_state = -1;
        return 0;
    }
    chain_taps_at = glGetUniformLocation(chain_program, "taps[0]");
    chain_passes_at = glGetUniformLocation(chain_program, "passes");
    glGenFramebuffers(1, &chain_fb);
    glGenTextures(2, chain_copy);
    d3d_gl_upload_unit();
    for (int i = 0; i < 2; ++i) {
        glBindTexture(GL_TEXTURE_2D, chain_copy[i]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, CHAIN_SIZE, CHAIN_SIZE);
    }
    unit_tex[upload_unit] = 0;     /* like the resource uploads */
    GLenum error = glGetError();
    if (error) {
        void_log("[gl] blur chain: setup error %04X, drawing", error);
        chain_release();
        chain_state = -1;
        return 0;
    }
    chain_state = 1;
    void_log("[gl] blur chain: compute program ready in %.1f ms", (double)(void_perf_now_ns() - start) / 1e6);
    return 1;
}

/* first: read, then what the last even draw left; second: what the last odd draw left. */
static void chain_dispatch(GLuint first, GLuint second)
{
    glUseProgram(chain_program);
    d3d_shader_forget_current();
    if (memcmp(chain_taps_held, chain_taps, sizeof chain_taps[0] * (size_t)d3d_gl_chain_held)) {
        glUniform4fv(chain_taps_at, CHAIN_TAPS * d3d_gl_chain_held, chain_taps[0][0]);
        memcpy(chain_taps_held, chain_taps, sizeof chain_taps[0] * (size_t)d3d_gl_chain_held);
    }
    if (chain_passes_held != d3d_gl_chain_held) glUniform1i(chain_passes_at, chain_passes_held = d3d_gl_chain_held);
    glBindImageTexture(0, first, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32F);
    glBindImageTexture(1, second, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT |
                    GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
}

static void chain_copy_first(void)
{
    glCopyImageSubData(chain_tex[0], GL_TEXTURE_2D, 0, 0, 0, 0, chain_copy[0], GL_TEXTURE_2D, 0, 0, 0, 0, CHAIN_SIZE, CHAIN_SIZE, 1);
}

/* Bits of both textures against the copies. Waits for the GPU: only for the first chains and the test options. */
static int chain_equal(void)
{
    static float px[2][CHAIN_SIZE * CHAIN_SIZE][4];
    int differs = 0;
    while (glGetError() != GL_NO_ERROR) {}
    glBindFramebuffer(GL_READ_FRAMEBUFFER, chain_fb);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    for (int i = 0; i < 2; ++i) {
        for (int k = 0; k < 2; ++k) {
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, k ? chain_copy[i] : chain_tex[i], 0);
            glReadPixels(0, 0, CHAIN_SIZE, CHAIN_SIZE, GL_RGBA, GL_FLOAT, px[k]);
        }
        for (int t = 0; t < CHAIN_SIZE * CHAIN_SIZE; ++t) differs += memcmp(px[0][t], px[1][t], 4) != 0;
    }
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    if (glGetError() != GL_NO_ERROR) differs = -1;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    RDEV->fbo_dirty = 1;
    ++chain_compared;
    chain_differs += differs != 0;
    return !differs;
}

/* Carry out the noted draws. */
void d3d_gl_chain_make(void)
{
    if (!d3d_gl_chain_held) return;
    if (chain_state < 100 || chain_option == 2) {             /* drawn already: the dispatch on copies must agree */
        chain_dispatch(chain_copy[0], chain_copy[1]);
        int equal = chain_equal();
        if (!equal && chain_option != 2) {
            void_log("[gl] blur chain: the dispatch differs from %d draws, drawing", d3d_gl_chain_held);
            chain_state = -1;
        } else if (chain_state < 100 && ++chain_state > CHAIN_CHECKS) {
            chain_state = 100;
            void_log("[gl] blur chain: on after %u equal chains (%d draws)", chain_compared, d3d_gl_chain_held);
        }
    } else {
        if (chain_option == 3) chain_copy_first();
        chain_dispatch(chain_tex[0], chain_tex[1]);
        if (chain_option == 3) {
            chain_dispatch(chain_copy[0], chain_copy[1]);
            chain_equal();
        }
        ++chain_count;
        chain_draws += (unsigned)d3d_gl_chain_held;
        if (chain_count == 1000) void_log("[gl] blur chain: 1000 dispatches for %u draws", chain_draws);
    }
    if (chain_option >= 2 && chain_compared % 500 == 0)
        void_log("[gl] blur chain test %d: %u chains compared, %u differ", chain_option, chain_compared, chain_differs);
    d3d_gl_chain_held = 0;
}

static GLuint chain_texture(const d3d_texture *t)
{
    return t && t->gl && t->target == GL_TEXTURE_2D && t->levels == 1 && t->width == CHAIN_SIZE && t->height == CHAIN_SIZE &&
        t->fmt && t->fmt->internal == GL_R32F && !TEX_RT(t)->rt_native && !TEX_RT(t)->rt_mip_skip &&
        !(t->usage & D3DUSAGE_AUTOGENMIPMAP) ? t->gl : 0;
}

/* One axis of the quad: from (at0, tex0) to (at1, tex1), positions in GL clip space. Every pixel centre must be
 * covered, and pixel i must read inside texel i with room for rounding. */
static int chain_axis(float at0, float at1, float tex0, float tex1)
{
    float p0 = (at0 + 1.0f) * (0.5f * CHAIN_SIZE), p1 = (at1 + 1.0f) * (0.5f * CHAIN_SIZE);
    if (p0 > p1) { float t = p0; p0 = p1; p1 = t; t = tex0; tex0 = tex1; tex1 = t; }
    if (!(p0 <= 0.4f) || !(p1 >= CHAIN_SIZE - 0.4f)) return 0;
    float step = (tex1 - tex0) * CHAIN_SIZE / (p1 - p0);
    float low = tex0 * CHAIN_SIZE + (0.5f - p0) * step, high = tex0 * CHAIN_SIZE + (CHAIN_SIZE - 0.5f - p0) * step - (CHAIN_SIZE - 1);
    return low > 0.05f && low < 0.95f && high > 0.05f && high < 0.95f;
}

/* The six indexed vertices are the two halves of a rectangle that maps pixel to texel. */
static int chain_quad(d3d_device *d, uint32_t base_vertex, uint32_t start_index)
{
    const d3d_vertex_element *pe = find_element(d, 0, 0), *te = find_element(d, 5, 0);
    d3d_buffer *ib = (d3d_buffer *)d->st.indices;
    if (!pe || !te || !ib || pe->stream >= 16 || pe->stream != te->stream || (pe->type != 2 && pe->type != 3) ||
        te->type < 1 || te->type > 3 || (d->st.stream_freq[0] & 0xC0000000u) || (d->st.stream_freq[pe->stream] & 0xC0000000u)) return 0;
    d3d_buffer *vb = (d3d_buffer *)d->st.streams[pe->stream];
    uint32_t wide = ib->format == 102 ? 4u : 2u, stride = d->st.stream_stride[pe->stream];
    if (!vb || ((uint64_t)start_index + 6u) * wide > ib->size) return 0;
    const uint8_t *indices = (const uint8_t *)GPTR(BUF_RT(ib)->rt_shadow) + start_index * wide;
    const uint8_t *vertices = (const uint8_t *)GPTR(BUF_RT(vb)->rt_shadow);
    float v[6][4];
    for (int i = 0; i < 6; ++i) {
        uint32_t index = 0;
        memcpy(&index, indices + (uint32_t)i * wide, wide);
        uint64_t at = (uint64_t)d->st.stream_offset[pe->stream] + (uint64_t)(uint32_t)(index + base_vertex) * stride;
        if (at + pe->offset + 8u > vb->size || at + te->offset + 8u > vb->size) return 0;
        memcpy(v[i], vertices + at + pe->offset, 8);
        memcpy(v[i] + 2, vertices + at + te->offset, 8);
    }
    float x0 = v[0][0], x1 = x0, y0 = v[0][1], y1 = y0, u0 = v[0][2], u1 = u0, w0 = v[0][3], w1 = w0;
    for (int i = 1; i < 6; ++i) {
        if (v[i][0] < x0) { x0 = v[i][0]; u0 = v[i][2]; }
        if (v[i][0] > x1) { x1 = v[i][0]; u1 = v[i][2]; }
        if (v[i][1] < y0) { y0 = v[i][1]; w0 = v[i][3]; }
        if (v[i][1] > y1) { y1 = v[i][1]; w1 = v[i][3]; }
    }
    unsigned corners[2] = { 0, 0 };
    for (int i = 0; i < 6; ++i) {
        int right = v[i][0] == x1, top = v[i][1] == y1;
        if ((!right && v[i][0] != x0) || (!top && v[i][1] != y0) || v[i][2] != (right ? u1 : u0) || v[i][3] != (top ? w1 : w0)) return 0;
        corners[i / 3] |= 1u << (right + 2 * top);
    }
    /* Three corners each, and the corners they miss lie across the diagonal. */
    unsigned missed = (corners[0] ^ 15u) | (corners[1] ^ 15u);
    if (x0 >= x1 || y0 >= y1 || __builtin_popcount(corners[0]) != 3 || __builtin_popcount(corners[1]) != 3 ||
        (missed != 9u && missed != 6u)) return 0;
    const float half = 1.0f / CHAIN_SIZE;                     /* vpHalfPixel; vpFlip turns y */
    return chain_axis(x0 + half, x1 + half, u0, u1) && chain_axis(half - y0, half - y1, w0, w1);
}

/* 0 = not a draw of a chain, 1 = noted, must not be drawn, 2 = noted, draw it all the same. */
static int chain_take(d3d_device *d, uint32_t primitive, uint32_t vertex_count, int indexed, uint32_t base_vertex,
    uint32_t start_index, const void *up_vertices, const void *up_indices)
{
    d3d_shader *ps = (d3d_shader *)d->st.ps, *vs = (d3d_shader *)d->st.vs;
    if (chain_state < 0 || !ps || !vs || !(pass_kind(ps) & PASS_BLUR16)) return 0;
    const uint32_t *rs = d->st.rs, *ss = d->st.ss[10], *view = d->st.viewport;
    d3d_surface *target = d->rt[0];
    if (!(pass_kind(vs) & PASS_QUAD) || primitive != 4 || vertex_count != 6 || !indexed || up_vertices || up_indices ||
        !target || !target->container || target->level || target->multisample || d->rt[1] || d->rt[2] || d->rt[3] || d->ds ||
        ui_surface(d, target) != target) return 0;
    GLuint from = chain_texture((const d3d_texture *)d->st.textures[10]), to = chain_texture(target->container);
    if (!from || !to || from == to || view[0] || view[1] || view[2] != CHAIN_SIZE || view[3] != CHAIN_SIZE || !covers_target(d, target) ||
        rs[7] || rs[52] || rs[27] || rs[15] || rs[152] || rs[194] || rs[22] != 1 || !(rs[168] & 1) ||
        ss[1] != 3 || ss[2] != 3 || ss[5] != 1 || ss[6] != 1 || ss[11]) return 0;
    extern uint32_t void_input_horizon_bits(void);
    if ((void_input_horizon_bits() & 0x7FFFFFFFu) || d3d_gl_query_open || d3d_decl_element((const d3d_decl *)d->st.decl, 9, 0) ||
        !d3d_rt_threaded() || tracing(d) || d->frame == trace_pixel_frame || depth_trace_remaining || drawid_enabled) return 0;
    if (!chain_quad(d, base_vertex, start_index) || !chain_ready()) return 0;
    float taps[CHAIN_TAPS][4];
    for (int i = 0; i < CHAIN_TAPS; ++i) {
        const float *c = (const float *)d->st.ps_f[100 + i];
        for (int k = 0; k < 2; ++k) {
            float texels = c[k] * CHAIN_SIZE, whole = roundf(texels);
            if (!(fabsf(texels - whole) < 0.01f) || !(fabsf(whole) <= 64.0f)) return 0;
            taps[i][k] = whole + 0.0f;
        }
        taps[i][2] = c[2];
        taps[i][3] = 0.0f;
    }
    int n = d3d_gl_chain_held;
    if (n && (n == CHAIN_MAX || from != chain_tex[n & 1] || to != chain_tex[~n & 1])) { d3d_gl_chain_make(); n = 0; }
    if (!n) {
        if (chain_state < 0) return 0;                        /* the comparison just failed */
        chain_tex[0] = from;
        chain_tex[1] = to;
        if (chain_state < 100 || chain_option == 2) chain_copy_first();
    }
    memcpy(chain_taps[n], taps, sizeof taps);
    d3d_gl_chain_held = n + 1;
    if (chain_state < 100 || chain_option == 2) return 2;
    surface_written(target);
    return 1;
}
