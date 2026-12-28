/* The end of a race frame in fewer passes. Included by d3d9_gl.c.
 *
 * The game's order, all full-screen and all but the last on textures of their own:
 *   C  scene + particles -> composite (RGBA16F)                     pixel shader 92C592AF
 *   3 half-size copies of the composite; exposure and bloom read the last one
 *   T  composite, exposure, bloom -> tone mapped picture (RGBA8)    222C19CE
 *   G  picture, colour table -> graded picture (RGBA8)              496CBF1F
 *   H  the 512x288 HUD texture is drawn and laid over the picture, twice, then the rest of the HUD   51DD4704
 * On a tiling GPU with little memory bandwidth (Mali-G76 MC4) these are 7 full-screen stores and loads, a third of the
 * GPU time. Here C, the copies, T, G and H are only noted. What reads the result gets it from one shader instead:
 *   the third copy     = 64 composite texels, computed from scene and particles (E)
 *   the final picture  = composite, tone mapping and grading in one shader, and both HUD layers in the same pass (M)
 * The textures left out keep the state VIRT: whoever reads one of them (or changes what it is made of, as long as its
 * own reader has not come) makes the noted draws happen first, as the game sent them; so does every record of the render
 * thread that is not known to be harmless (d3d_gl_post_settle). When the next frame overwrites the inputs, the textures are
 * LOST; a read of such a texture switches this file off for the rest of the run. To meet such readers without a wrong
 * picture, the first post_watch_frames frames of every race draw everything as the game does and only watch.
 *
 * Option gles-post, sum of: 1 C and the copies, 2 T and G in one shader (needs 1), 4 the HUD layers. 0 = as the game.
 * What bends the light behind it (falling glass in the menus) reads a full-size copy of the scene, made in the middle of the
 * scene's pass. With 1 the two textures change their GL names instead (post_twin): the copy is the picture itself, and the
 * next draw to the scene first fills its new target from there, in the pass that would have loaded the old one.
 * With 1 alone the picture differs from the game's order by the rounding of the RGBA16F composite that no longer exists.
 * With 2 also by the filter of G, which reads the tone mapped picture about 0.1 texel beside the texel's centre and so
 * mixes in a tenth of the neighbour: the merged shader reads the pixel itself, the picture is a little sharper. */
enum { POST_COMPOSITE = 1, POST_GRADE = 2, POST_HUD = 4 };
enum { POST_NONE, POST_VIRT, POST_LOST };
#define POST_STRIDE 64u
#define POST_ITEMS 4
#define POST_TAIL offsetof(d3d_state, vs_f)

typedef struct {
    uint32_t rs[256], ss[20][14];
    uint8_t tail[sizeof(d3d_state) - POST_TAIL];
    d3d_surface *rt;
    d3d_texture *swapped;          /* H: the HUD texture and the GL name it had */
    GLuint swapped_gl;
    uint32_t stride;
    uint8_t vertex[6 * POST_STRIDE];
    float uv[2][4];                /* texture coordinates 0.xy and 0.zw at the lower left and upper right of the target */
} post_note;
typedef struct { GLuint tex; d3d_surface *s; int state; } post_texture;

#define POST_DEFAULT 5
#define POST_MEDIUM 4                     /* graphics quality 1 to 3: only what leaves every pixel as it is, d3d9_gllight.inc */
static volatile int gles_post = -1;       /* option gles-post; tests poke it, the next composite takes it up */
int d3d_gl_post_held;                     /* textures left out or draws noted: the render thread asks before every record */
static volatile int post_watch_frames = 60;
static int post_watch, post_real;         /* frames still to watch; this frame is drawn as the game does */
static uint32_t post_last = 0u - 1000u;   /* frame of the last composite */
static int post_now;                      /* gles_post for this frame */
static int post_busy, post_off;
static uint64_t post_bits;                /* a bit per GL name (modulo 64) that matters here */
static post_note post_c, post_t, post_item[POST_ITEMS];
static int post_items, post_merged;       /* waiting for the final picture; the first one is the shader M */
static post_texture post_comp, post_half, post_quarter, post_ldr;
static GLuint post_scene, post_part, post_exposure, post_bloom, post_table, post_final;
static struct { d3d_surface *src, *dst; GLuint from, to; } post_twin;     /* src was copied to dst: `to` holds the picture, `from` rubbish */
static uint64_t post_twins, post_twins_made;
static int post_copies, post_tone_taken, post_grade_taken;  /* copies noted, 3 = E is drawn; T, G have come */
static GLuint post_spare; static uint32_t post_spare_w, post_spare_h;
static uint64_t post_frames, post_made, post_flushed;
static GLuint post_vao, post_sampler[2];
static struct { GLuint gl; GLint at, k; int failed; } post_program[6];
GLuint d3d_port_program(const char *name, const char *vs, const char *ps);   /* d3d9_shader.c */
void d3d_shader_forget_current(void);
static void gl_blit(d3d_surface *src, const uint32_t *sr, d3d_surface *dst, const uint32_t *dr, uint32_t filter);
static int gl_read_rgba(d3d_surface *s, const uint32_t *r, float *out);
static int covers_surface(const uint32_t *r, const d3d_surface *s);
static int gl_draw(d3d_device *d, uint32_t primitive, uint32_t start_vertex, uint32_t vertex_count,
    uint32_t prim_count, int indexed, uint32_t base_vertex, uint32_t start_index, uint32_t min_index,
    const void *up_vertices, uint32_t up_stride, uint32_t up_vertex_bytes, const void *up_indices, int up_index32);


static GLuint post_name(const d3d_surface *s)
{
    return s && s->container && !s->level && !s->multisample ? s->container->gl : 0;
}

static void post_index(void)
{
    const GLuint names[] = { post_comp.state ? post_comp.tex : 0, post_half.state ? post_half.tex : 0, post_quarter.state ? post_quarter.tex : 0,
        post_ldr.state ? post_ldr.tex : 0, d3d_gl_post_held ? post_scene : 0, d3d_gl_post_held ? post_part : 0,
        d3d_gl_post_held ? post_exposure : 0, d3d_gl_post_held ? post_bloom : 0, post_items ? post_table : 0, post_items ? post_final : 0 };
    post_bits = 0;
    for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) if (names[i]) post_bits |= 1ull << (names[i] & 63u);
    for (int i = 0; i < post_items; ++i) if (post_item[i].swapped_gl) post_bits |= 1ull << (post_item[i].swapped_gl & 63u) | 1ull << (post_item[i].swapped->gl & 63u);
    if (post_twin.src) post_bits |= 1ull << (post_twin.from & 63u) | 1ull << (post_twin.to & 63u);
}

static void post_update(void)
{
    d3d_gl_post_held = post_items || post_comp.state == POST_VIRT || post_ldr.state == POST_VIRT || post_twin.src;
    post_index();
}

/* ---- noted draws as the game sent them */
static void post_state_out(post_note *n, const d3d_device *d)
{
    memcpy(n->rs, d->st.rs, sizeof n->rs);
    memcpy(n->ss, d->st.ss, sizeof n->ss);
    memcpy(n->tail, (const uint8_t *)&d->st + POST_TAIL, sizeof n->tail);
}

static void post_state_in(const post_note *n, d3d_device *d)
{
    memcpy(d->st.rs, n->rs, sizeof n->rs);
    memcpy(d->st.ss, n->ss, sizeof n->ss);
    memcpy((uint8_t *)&d->st + POST_TAIL, n->tail, sizeof n->tail);
    ++d3d_constant_generation;
}

/* For a draw that waits: without the textures its shader does not read, they may be freed meanwhile. */
static void post_state_note(post_note *n, d3d_device *d)
{
    uint32_t samplers = srgb_pixel_samplers(d);
    void *textures[20] = { NULL };
    post_state_out(n, d);
    for (int i = 0; i < 16; ++i) if (samplers >> i & 1u) textures[i] = d->st.textures[i];
    memcpy(n->tail + offsetof(d3d_state, textures) - POST_TAIL, textures, sizeof textures);
}

static const d3d_state *post_state(const post_note *n)
{
    return (const d3d_state *)(const void *)(n->tail - POST_TAIL);     /* only vs_f and what follows */
}

static int gl_draw_once(d3d_device *d, uint32_t primitive, uint32_t start_vertex, uint32_t vertex_count,
    uint32_t prim_count, int indexed, uint32_t base_vertex, uint32_t start_index, uint32_t min_index,
    const void *up_vertices, uint32_t up_stride, uint32_t up_vertex_bytes, const void *up_indices, int up_index32);

static void post_replay(const post_note *n, d3d_surface *ds)
{
    static post_note game;
    d3d_device *d = RDEV;
    d3d_surface *rt[4], *old_ds = d->ds;
    GLuint name = 0;
    int busy = post_busy;
    memcpy(rt, d->rt, sizeof rt);
    post_state_out(&game, d);
    post_state_in(n, d);
    memset(d->st.streams, 0, sizeof d->st.streams);     /* the vertices are in the note, the buffers may be gone */
    d->st.indices = NULL;
    d->rt[0] = n->rt; d->rt[1] = d->rt[2] = d->rt[3] = NULL;
    d->ds = ds;
    d->fbo_dirty = 1;
    if (n->swapped) { name = n->swapped->gl; n->swapped->gl = n->swapped_gl; }
    post_busy = 1;
    gl_draw_once(d, 4, 0, 6, 2, 0, 0, 0, 0, n->vertex, n->stride, 6 * n->stride, NULL, 0);
    post_busy = busy;
    if (n->swapped) n->swapped->gl = name;
    memcpy(d->rt, rt, sizeof rt);
    d->ds = old_ds;
    d->fbo_dirty = 1;
    post_state_in(&game, d);
}

static void post_copy(d3d_surface *from, d3d_surface *to)
{
    uint32_t a[4] = { 0, 0, from->width, from->height }, b[4] = { 0, 0, to->width, to->height };
    int busy = post_busy;
    post_busy = 1;
    gl_blit(from, a, to, b, 2);
    post_busy = busy;
}

/* Where a plain target of one level keeps its GL name; the scene of the menus is no texture of the game. */
static GLuint *post_place(d3d_surface *s)
{
    d3d_texture *t = s->container;
    if (s->multisample || s->level) return NULL;
    return !t ? &s->gl : t->levels == 1 && t->target == GL_TEXTURE_2D && (t->usage & D3DUSAGE_RENDERTARGET) && !t->applied_base_level ? &t->gl : NULL;
}

/* The full-size copy by names. */
static int post_swap_names(d3d_surface *src, d3d_surface *dst)
{
    GLuint *a = post_place(src), *b = post_place(dst);
    if (!a || !b || a == b || !*a || !*b || scene_phase || scene_promoted || scene_color || tracing(RDEV)) return 0;
    GLuint name = *a;
    *a = *b;
    *b = name;
    post_twin.src = src; post_twin.dst = dst; post_twin.from = *a; post_twin.to = *b;
    RDEV->fbo_dirty = 1;
    surface_written(dst);
    ++post_twins;
    post_update();
    return 1;
}

/* Somebody reads the first texture again, or changes one of the two: the copy after all. */
static void post_twin_make(void)
{
    if (!post_twin.src) return;
    d3d_surface *from = post_twin.dst, *to = post_twin.src;
    post_twin.src = NULL;
    ++post_twins_made;
    post_copy(from, to);
    post_update();
}

static void post_twin_touch(const d3d_surface *s, int write)
{
    if (post_twin.src && !post_busy && (s == post_twin.src || (write && s == post_twin.dst))) post_twin_make();
}

/* The textures that were left out, from inputs that are still there. */
static void post_make(void)
{
    if (post_comp.state != POST_VIRT && post_ldr.state != POST_VIRT) return;
    int comp = post_comp.state, half = post_half.state, quarter = post_quarter.state, ldr = post_ldr.state;
    post_comp.state = post_half.state = post_quarter.state = post_ldr.state = POST_NONE;
    if (post_real) { post_update(); return; }      /* they were drawn */
    if (comp == POST_VIRT) post_replay(&post_c, NULL);
    if (half == POST_VIRT) post_copy(post_comp.s, post_half.s);
    if (quarter == POST_VIRT) post_copy(post_half.s, post_quarter.s);
    if (ldr == POST_VIRT) post_replay(&post_t, NULL);
    ++post_made;
    post_update();
}

/* A reader of the textures that were left out may still come: E or T is missing, or G. */
static int post_open(void)
{
    return (post_comp.state == POST_VIRT && !(post_copies == 3 && post_tone_taken)) || (post_ldr.state == POST_VIRT && !post_grade_taken);
}

static void post_lose(void)
{
    post_texture *all[] = { &post_comp, &post_half, &post_quarter, &post_ldr };
    for (int i = 0; i < 4; ++i) if (all[i]->state == POST_VIRT) all[i]->state = POST_LOST;
    post_update();
}

/* ---- the shaders */
static const char post_vs[] =
    "#version 310 es\n"
    "precision highp float;\n"
    "uniform highp vec4 at[4];\n"
    "out highp vec4 uv0;\n"
    "out highp vec4 uv1;\n"
    "void main()\n"
    "{\n"
    "    vec2 p = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));\n"
    "    uv0 = mix(at[0], at[1], p.xyxy);\n"
    "    uv1 = mix(at[2], at[3], p.xyxy);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
/* uv0.xy: composite, uv0.zw: bloom, uv1.xy: grading (vignette). k: the constants the three shaders of the game use. */
#define POST_HEAD \
    "#version 310 es\n" \
    "precision highp float;\n" \
    "precision highp sampler2D;\n" \
    "uniform highp vec4 k[14];\n" \
    "uniform sampler2D scene;\n" \
    "uniform sampler2D part;\n" \
    "in highp vec4 uv0;\n" \
    "in highp vec4 uv1;\n" \
    "layout(location = 0) out highp vec4 color;\n" \
    "highp vec4 composite(highp vec4 s, highp vec4 r0)\n" \
    "{\n" \
    "    vec4 r2 = k[0].xxxx * vec2(1.0, 0.0).xxxy + vec2(1.0, 0.0).yyyx;\n" \
    "    r0 = r0 * r2;\n" \
    "    r0.xyz = r0.xyz * k[0].yyy;\n" \
    "    r0.w = r0.w * -k[0].y + 1.0;\n" \
    "    return vec4(s.xyz * r0.www + r0.xyz, s.w);\n" \
    "}\n"
static const char post_eighth[] = POST_HEAD
    "void main()\n"
    "{\n"
    "    highp vec2 size = vec2(textureSize(scene, 0)), corner = floor(gl_FragCoord.xy) * 8.0 + 1.0;\n"
    "    vec4 sum = vec4(0.0);\n"
    "    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {\n"
    "        highp vec2 p = (corner + vec2(ivec2(x, y) * 2)) / size;\n"
    "        sum += composite(textureLod(scene, p, 0.0), textureLod(part, mix(uv1.xy, uv1.zw, p), 0.0));\n"
    "    }\n"
    "    color = sum * 0.0625;\n"
    "}\n";
/* back-on-air src/deband.cpp (xenophobentx, MIT): dither both 8-bit writes. */
#define POST_TONE \
    "uniform bool boa_deband;\n" \
    "highp float boa_noise() { return (fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0; }\n" \
    "uniform sampler2D exposure;\n" \
    "uniform sampler2D bloom;\n" \
    "const float FLT_MAX = 1e38;\n" \
    "highp vec3 encode(highp vec3 c)\n" \
    "{\n" \
    "    c = clamp(c, 0.0, 1.0);\n" \
    "    return mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, 12.92 * c, lessThanEqual(c, vec3(0.0031308)));\n" \
    "}\n" \
    "highp vec4 tone(highp vec4 s)\n" \
    "{\n" \
    "    vec4 r0 = texture(exposure, vec2(0.5)), r1, r2;\n" \
    "    r0.x = k[1].x * r0.x + -1.0;\n" \
    "    r0.x = k[1].y * r0.x + 1.0;\n" \
    "    r0.xyz = r0.xxx * s.xyz;\n" \
    "    r0.w = dot(r0.xyz, vec3(0.212500005, 0.71539998, 0.072099998));\n" \
    "    r1.x = pow(abs(r0.w), k[1].z);\n" \
    "    r0.w = r0.w == 0.0 ? FLT_MAX : 1.0 / r0.w;\n" \
    "    r1.y = r1.x + k[1].w;\n" \
    "    r1.y = r1.y == 0.0 ? FLT_MAX : 1.0 / r1.y;\n" \
    "    r1.x = r1.x * r1.y;\n" \
    "    r1.x = r1.x * k[2].x;\n" \
    "    r0.w = r0.w * r1.x;\n" \
    "    r0.xyz = r0.xyz * r0.www;\n" \
    "    r1 = texture(bloom, uv0.zw);\n" \
    "    r2.xyz = exp2(log2(r1.xyz) * k[3].xxx);\n" \
    "    r1.xyz = vec3(1.0) - clamp(r2.xyz, 0.0, 1.0);\n" \
    "    highp vec3 L = r0.xyz * r1.xyz + r2.xyz;\n" \
    "    if (boa_deband) L += vec3(boa_noise()) * max(2.2749 * pow(max(L, vec3(0.0)), vec3(1.0/1.714)), vec3(1.0/12.92));\n" \
    "    return vec4(encode(L), s.w);\n" \
    "}\n"
static const char post_tone[] = POST_HEAD POST_TONE
    "void main()\n"
    "{\n"
    "    color = tone(composite(texture(scene, uv0.xy), texture(part, uv0.xy)));\n"
    "}\n";
static const char post_grade[] = POST_HEAD POST_TONE
    "uniform sampler2D table;\n"
    "void main()\n"
    "{\n"
    "    highp vec4 r1 = tone(composite(texture(scene, uv0.xy), texture(part, uv0.xy))), r0, r2, r3, r4;\n"
    "    color.w = r1.w;\n"
    "    r0.x = k[6].x == 0.0 ? FLT_MAX : 1.0 / k[6].x;\n"
    "    r2.yzw = r1.xyz * k[8].xxx;\n"
    "    r0.x = r0.x * r2.w;\n"
    "    r0.y = fract(abs(r0.x));\n"
    "    r0.x = r0.x >= 0.0 ? r0.y : -r0.y;\n"
    "    r0.x = r0.x * k[6].x;\n"
    "    r0.y = r1.z * k[8].x + -r0.x;\n"
    "    r0.x = r0.x * k[5].x;\n"
    "    r0.y = r0.y + k[7].x;\n"
    "    r2.x = r2.y * k[6].x + r0.y;\n"
    "    r3.x = r2.x + k[6].x;\n"
    "    r4 = texture(table, r2.xz);\n"
    "    r3.y = r2.z;\n"
    "    r2 = texture(table, r3.xy);\n"
    "    r3.xyz = mix(r4.xyz, r2.xyz, r0.xxx);\n"
    "    r0.xyz = mix(r1.xyz, r3.xyz, k[4].xxx);\n"
    "    r1.xyz = mix(r0.xyz, k[9].xyz, k[9].www);\n"
    "    r0.w = k[10].x == 0.0 ? FLT_MAX : 1.0 / k[10].x;\n"
    "    r2.xy = uv1.xy - k[13].xy;\n"
    "    r3.y = k[13].w == 0.0 ? FLT_MAX : 1.0 / k[13].w;\n"
    "    r1.w = r2.y * r3.y;\n"
    "    r0.w = clamp(r0.w * r1.w, 0.0, 1.0);\n"
    "    r1.w = r0.w * -2.0 + 3.0;\n"
    "    r0.w = r0.w * r0.w;\n"
    "    r0.w = r1.w * r0.w;\n"
    "    r1.w = pow(abs(r0.w), k[10].y);\n"
    "    r4.xyz = mix(r1.xyz, r0.xyz, r1.www);\n"
    "    r0.xyz = k[11].xyz - r4.xyz;\n"
    "    r3.x = k[13].z == 0.0 ? FLT_MAX : 1.0 / k[13].z;\n"
    "    r1.xy = r2.xy * r3.xy - 0.5;\n"
    "    r1.xy = r1.xy * k[12].xy;\n"
    "    r0.w = dot(r1.xy, r1.xy);\n"
    "    r0.w = r0.w == 0.0 ? FLT_MAX : inversesqrt(abs(r0.w));\n"
    "    r0.w = r0.w == 0.0 ? FLT_MAX : 1.0 / r0.w;\n"
    "    r0.w = r0.w - k[12].z;\n"
    "    r1.x = k[12].w - k[12].z;\n"
    "    r1.x = r1.x == 0.0 ? FLT_MAX : 1.0 / r1.x;\n"
    "    r0.w = clamp(r0.w * r1.x, 0.0, 1.0);\n"
    "    r1.x = r0.w * -2.0 + 3.0;\n"
    "    r0.w = r0.w * r0.w;\n"
    "    r0.w = r1.x * r0.w;\n"
    "    color.xyz = r0.www * r0.xyz + r4.xyz;\n"
    "    if (boa_deband) color.xyz += vec3(boa_noise());\n"
    "}\n";

/* The depth of the lighting pass before anything is drawn in it (light_depth, d3d9_gllight.inc); "bloom" is unit 3. */
static const char post_depth[] =
    "#version 310 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D bloom;\n"
    "void main()\n"
    "{\n"
    "    gl_FragDepth = texelFetch(bloom, ivec2(gl_FragCoord.xy), 0).x;\n"
    "}\n";
/* The same from the depth of the G-buffer itself: the column to the left, the first one twice (d3d9_glswap.inc). */
static const char post_left[] =
    "#version 310 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D bloom;\n"
    "void main()\n"
    "{\n"
    "    ivec2 at = ivec2(gl_FragCoord.xy);\n"
    "    gl_FragDepth = texelFetch(bloom, ivec2(max(at.x - 1, 0), at.y), 0).x;\n"
    "}\n";
/* The scene goes on in another texture (post_twin_fill). */
static const char post_same[] =
    "#version 310 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D scene;\n"
    "layout(location = 0) out highp vec4 color;\n"
    "void main()\n"
    "{\n"
    "    color = texelFetch(scene, ivec2(gl_FragCoord.xy), 0);\n"
    "}\n";
enum { POST_EIGHTH, POST_TONE_MAP, POST_GRADING, POST_DEPTH, POST_SAME, POST_LEFT, POST_PROGRAMS };
static const char *const post_text[POST_PROGRAMS] = { post_eighth, post_tone, post_grade, post_depth, post_same, post_left };
_Static_assert(sizeof post_program / sizeof post_program[0] == POST_PROGRAMS, "one entry for each program");

/* The port's own programs for the pack builders (d3d9_progpack.inc), any thread; 0: no more. */
int d3d_gl_port_texts(unsigned i, const char **vs, const char **ps)
{
    if (i >= sizeof post_text / sizeof post_text[0]) return 0;
    *vs = post_vs; *ps = post_text[i];
    return 1;
}

static int post_ready(int which)
{
    static const char *const name[] = { "eighth", "tone", "grade", "depth", "same", "left" };
    static const char *const samplers[] = { "scene", "part", "exposure", "bloom", "table" };
    if (post_program[which].gl || post_program[which].failed) return !post_program[which].failed;
    GLuint gl = d3d_port_program(name[which], post_vs, post_text[which]);
    if (!gl) { post_program[which].failed = 1; return 0; }
    post_program[which].at = glGetUniformLocation(gl, "at[0]");
    post_program[which].k = glGetUniformLocation(gl, "k[0]");
    glUseProgram(gl);
    glUniform1i(glGetUniformLocation(gl, "boa_deband"), ss_boa_get(BOA_DEBAND));
    d3d_shader_forget_current();
    for (int i = 0; i < 5; ++i) {
        GLint at = glGetUniformLocation(gl, samplers[i]);
        if (at >= 0) glUniform1i(at, i);
    }
    if (!post_vao) glGenVertexArrays(1, &post_vao);
    if (!post_sampler[0]) {
        glGenSamplers(2, post_sampler);
        for (int i = 0; i < 2; ++i) {
            glSamplerParameteri(post_sampler[i], GL_TEXTURE_MIN_FILTER, i ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(post_sampler[i], GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(post_sampler[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glSamplerParameteri(post_sampler[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }
    post_program[which].gl = gl;
    return 1;
}

static void post_release(void)
{
    post_items = 0;
    post_comp.state = post_half.state = post_quarter.state = post_ldr.state = POST_NONE;
    d3d_gl_post_held = 0;
    post_bits = 0;
    post_twin.src = NULL;
    for (int i = 0; i < POST_PROGRAMS; ++i) {
        if (post_program[i].gl) glDeleteProgram(post_program[i].gl);
        post_program[i].gl = 0; post_program[i].failed = 0;
    }
    if (post_vao) glDeleteVertexArrays(1, &post_vao);
    if (post_sampler[0]) glDeleteSamplers(2, post_sampler);
    if (post_spare) glDeleteTextures(1, &post_spare);
    post_vao = post_sampler[0] = post_sampler[1] = post_spare = 0;
    post_spare_w = post_spare_h = 0;
}

static void post_bind(unsigned unit, GLuint tex, int linear)
{
    if (unit_tex[unit] != tex || unit_target[unit] != GL_TEXTURE_2D) {
        activate_unit(unit);
        glBindTexture(GL_TEXTURE_2D, tex);
        unit_tex[unit] = tex;
        unit_target[unit] = GL_TEXTURE_2D;
    }
    unit_storage[unit] = tex;
    if (unit_sampler[unit] != post_sampler[linear]) { glBindSampler(unit, post_sampler[linear]); unit_sampler[unit] = post_sampler[linear]; }
}

/* One of the three shaders over the whole of a target. ds: what the pass goes on with, NULL: nothing. */
static void post_draw(int which, d3d_surface *to, d3d_surface *ds)
{
    d3d_device *d = RDEV;
    gl_targets targets = { .color = { to }, .depth = ds };
    GLfloat at[4][4], k[14][4];
    d->fbo_dirty = 1;
    bind_draw_targets_mode(d, &targets, 0);
    if (pass_opened) {
        GLenum old = GL_COLOR_ATTACHMENT0;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &old);
        pass_opened = 0;
    }
    set_capability(GL_DEPTH_TEST, 0);
    set_capability(GL_STENCIL_TEST, 0);
    set_capability(GL_CULL_FACE, 0);
    set_capability(GL_BLEND, 0);
    set_capability(GL_SCISSOR_TEST, 0);
    set_capability(GL_POLYGON_OFFSET_FILL, 0);
    if (srgb_write_control) glDisable(GL_FRAMEBUFFER_SRGB_EXT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);
    glViewport(0, 0, (GLsizei)to->width, (GLsizei)to->height);
    raster_state_valid = 0;
    memset(at, 0, sizeof at);
    memset(k, 0, sizeof k);
    const d3d_state *c = post_state(&post_c), *t = post_state(&post_t), *g = post_state(&post_item[0]);
    k[0][0] = c->ps_f[100][3];
    k[0][1] = c->ps_f[101][0];
    if (which == POST_SAME) {
        post_bind(0, post_twin.to, 0);
    } else if (which == 0) {
        for (int i = 2; i < 4; ++i) { memcpy(at[i], post_c.uv[0], 8); memcpy(at[i] + 2, post_c.uv[1], 8); }
    } else {
        for (int i = 0; i < 2; ++i) { memcpy(at[i], post_c.uv[i], 8); memcpy(at[i] + 2, post_t.uv[i] + 2, 8); }
        memcpy(k[1], t->ps_f[100], 48);
        if (which == 2) {
            for (int i = 0; i < 2; ++i) memcpy(at[2 + i], post_item[0].uv[i], 8);
            memcpy(k[4], g->ps_f[101], 160);
        }
        post_bind(2, post_exposure, 0);
        post_bind(3, post_bloom, 1);
        if (which == 2) post_bind(4, post_table, 1);
    }
    if (which != POST_SAME) {
        post_bind(0, post_scene, which == 0);
        post_bind(1, post_part, 1);
    }
    glUseProgram(post_program[which].gl);
    d3d_shader_forget_current();
    glUniform4fv(post_program[which].at, 4, at[0]);
    glUniform4fv(post_program[which].k, which == 2 ? 14 : which == 1 ? 4 : 1, k[0]);
    glBindVertexArray(post_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(vao);
    glUseProgram(0);
    d->fbo_dirty = 1;
    ++draw_calls;
}

/* The final picture: everything that waits for it, in the pass that ds belongs to. */
static void post_flush(d3d_surface *ds)
{
    if (!post_items) return;
    int n = post_items;
    d3d_surface *to = post_item[0].rt;
    if (ds && (ds->width < to->width || ds->height < to->height)) ds = NULL;
    post_items = 0;                /* a replayed draw must not come back here */
    for (int i = 0; i < n; ++i) {
        if (!i && post_merged) post_draw(2, to, ds);
        else post_replay(&post_item[i], ds);
        post_item[i].swapped = NULL;
        post_item[i].swapped_gl = 0;
    }
    if (n > 1) ++post_flushed;
    post_final = 0;
    post_update();
}

static void post_fail(const char *why, GLuint tex)
{
    if (!post_off) void_log("[post] off: %s (texture %u, frame %u)", why, tex, RDEV->frame);
    post_off = 1;
}

/* Something outside the known order reads or writes a texture. */
static void post_touch(GLuint tex, int write)
{
    if (!tex || !(post_bits >> (tex & 63u) & 1u)) return;
    if (post_twin.src && (tex == post_twin.from || (write && tex == post_twin.to))) post_twin_make();      /* names of textures; see post_twin_touch */
    if (post_items) {
        int ours = tex == post_final;
        for (int i = 0; i < post_items; ++i) ours |= post_item[i].swapped_gl == tex && write;
        ours |= write && (tex == post_table || (post_merged && (tex == post_scene || tex == post_part || tex == post_exposure || tex == post_bloom)));
        if (ours) post_flush(tex == post_final && write ? RDEV->ds : NULL);
    }
    post_texture *all[] = { &post_comp, &post_half, &post_quarter, &post_ldr };
    for (int i = 0; i < 4; ++i) if (all[i]->state && all[i]->tex == tex) {
        if (all[i]->state == POST_VIRT) post_make();
        else {
            if (!write) post_fail("a texture that was left out is read a frame later", tex);
            all[i]->state = POST_NONE;
            post_update();
        }
    }
    if (write && d3d_gl_post_held && (tex == post_scene || tex == post_part || tex == post_exposure || tex == post_bloom)) {
        /* The next frame starts on them: the usual end. In the same frame somebody may still come. */
        if (post_open() || RDEV->frame == post_last) post_make();
        else post_lose();
    }
}

/* A new number when a race begins or goes on after a pause: the game's own count of race frames stood still. */
static unsigned race_epoch(const d3d_device *d)
{
    extern unsigned port_fps_race_frames(void);      /* fps_unlock.c */
    static unsigned seen, epoch;
    static uint32_t moved;
    unsigned now = port_fps_race_frames();
    if (now == seen) return epoch;
    if (d->frame - moved > 15u) ++epoch;
    seen = now;
    moved = d->frame;
    return epoch;
}

static int gpu_default(const d3d_device *d, int value);      /* d3d9_gllight.inc */
static int light_medium_default(const d3d_device *d, int value);
static int post_option(const d3d_device *d)
{
    if (gles_post < 0) {
        const char *text = getenv("SS_GLES_POST");
        gles_post = text && *text ? atoi(text) & 7 : gpu_default(d, POST_DEFAULT) | light_medium_default(d, POST_MEDIUM);
        void_log("[post] option %d", gles_post);
    }
    return gles_post;
}

static int post_reads_vertex_textures(const d3d_device *d) { return d->st.textures[16] || d->st.textures[17] || d->st.textures[18] || d->st.textures[19]; }

/* The draw at hand goes on with the picture that was copied: it starts with it, in the same pass. */
static void post_twin_fill(d3d_device *d)
{
    d3d_surface *to = post_twin.src;
    if (!to || d->rt[0] != to || d->rt[1] || d->rt[2] || d->rt[3] || (d->ds && (d->ds->multisample || d->ds->width != to->width || d->ds->height != to->height)) ||
        !post_ready(POST_SAME)) return;
    post_draw(POST_SAME, to, d->ds);
    post_twin.src = NULL;
    post_update();
}

static void post_before_draw(d3d_device *d)
{
    if (!post_bits) return;
    uint32_t samplers = srgb_pixel_samplers(d);
    if (post_reads_vertex_textures(d)) samplers |= 0xF0000u;
    for (uint32_t m = samplers; m; m &= m - 1) {
        const d3d_texture *t = (const d3d_texture *)d->st.textures[__builtin_ctz(m)];
        if (t) post_touch(t->gl, 0);
    }
    if (post_twin.src) post_twin_fill(d);
    for (int i = 0; i < 4; ++i) if (d->rt[i]) post_twin_touch(d->rt[i], 1), post_touch(post_name(d->rt[i]), 1);
}

/* ---- the draws of the known order */

/* The quad covers every pixel centre of a w x h target and pixel i reads inside texel i; its six vertices are kept. */
static int post_quad(d3d_device *d, post_note *n, int indexed, uint32_t start_vertex, uint32_t base_vertex, uint32_t start_index)
{
    const d3d_decl *decl = (const d3d_decl *)d->st.decl;
    d3d_buffer *vb = (d3d_buffer *)d->st.streams[0], *ib = (d3d_buffer *)d->st.indices;
    uint32_t stride = d->st.stream_stride[0];
    if (!decl || !vb || !stride || stride > POST_STRIDE || (d->st.stream_freq[0] & 0xC0000000u) || (indexed && !ib)) return 0;
    for (int i = 0; i < decl->count; ++i) if (decl->elements[i].type < 17 && decl->elements[i].stream) return 0;
    for (uint32_t i = 0; i < 6; ++i) {
        uint32_t index = start_vertex + i;
        if (indexed) {
            uint32_t wide = ib->format == 102 ? 4u : 2u;
            if (((uint64_t)start_index + 6u) * wide > ib->size) return 0;
            index = 0;
            memcpy(&index, (const uint8_t *)GPTR(BUF_RT(ib)->rt_shadow) + (start_index + i) * wide, wide);
            index += base_vertex;
        }
        uint64_t at = (uint64_t)d->st.stream_offset[0] + (uint64_t)index * stride;
        if (at + stride > vb->size) return 0;
        memcpy(n->vertex + i * stride, (const uint8_t *)GPTR(BUF_RT(vb)->rt_shadow) + at, stride);
    }
    n->stride = stride;
    return 1;
}

static int post_rect(d3d_device *d, post_note *n, uint32_t w, uint32_t h, int pairs)
{
    const d3d_vertex_element *pe = find_element(d, 0, 0), *te = find_element(d, 5, 0);
    if (!pe || !te || pe->usage != 0 || (pe->type != 2 && pe->type != 3) || te->type < 1 || te->type > 3 || (pairs == 2 && te->type != 3) ||
        pe->offset + 8u > n->stride || te->offset + 8u * (uint32_t)pairs > n->stride) return 0;
    float p[6][2], t[6][4];
    int low[2] = { 0, 0 }, high[2] = { 0, 0 };
    for (int i = 0; i < 6; ++i) {
        memcpy(p[i], n->vertex + (uint32_t)i * n->stride + pe->offset, 8);
        memset(t[i], 0, 16);
        memcpy(t[i], n->vertex + (uint32_t)i * n->stride + te->offset, 8u * (size_t)pairs);
        for (int a = 0; a < 2; ++a) {
            if (p[i][a] < p[low[a]][a]) low[a] = i;
            if (p[i][a] > p[high[a]][a]) high[a] = i;
        }
    }
    unsigned corners[2] = { 0, 0 };
    for (int i = 0; i < 6; ++i) {
        int right = p[i][0] == p[high[0]][0], top = p[i][1] == p[high[1]][1];
        if ((!right && p[i][0] != p[low[0]][0]) || (!top && p[i][1] != p[low[1]][1])) return 0;
        for (int c = 0; c < 2 * pairs; ++c) if (t[i][c] != t[c & 1 ? (top ? high[1] : low[1]) : (right ? high[0] : low[0])][c]) return 0;
        corners[i / 3] |= 1u << (right + 2 * top);
    }
    unsigned missed = (corners[0] ^ 15u) | (corners[1] ^ 15u);
    if (__builtin_popcount(corners[0]) != 3 || __builtin_popcount(corners[1]) != 3 || (missed != 9u && missed != 6u)) return 0;
    for (int a = 0; a < 2; ++a) {
        /* vpFlip and vpHalfPixel: the target's row 0 is the upper edge. */
        double size = a ? h : w, from = a ? 1.0 / size - p[high[1]][1] : p[low[0]][0] + 1.0 / size;
        double to = a ? 1.0 / size - p[low[1]][1] : p[high[0]][0] + 1.0 / size;
        const float *tf = t[a ? high[1] : low[0]], *tt = t[a ? low[1] : high[0]];
        if (!(to - from > 1.0) || !((from + 1.0) * 0.5 * size <= 0.45) || !((to + 1.0) * 0.5 * size >= size - 0.45)) return 0;
        for (int c = a; c < 2 * pairs; c += 2) {
            double step = ((double)tt[c] - tf[c]) / (to - from);
            double first = tf[c] + (-1.0 - from) * step, last = tf[c] + (1.0 - from) * step;
            if (c < 2) {
                double lo = (first * size) + 0.5 * step * 2.0, hi = last * size - 0.5 * step * 2.0 - (size - 1.0);
                if (!(lo > 0.02) || !(lo < 0.98) || !(hi > 0.02) || !(hi < 0.98)) return 0;
            }
            n->uv[0][c] = (float)first;
            n->uv[1][c] = (float)last;
        }
    }
    return 1;
}

/* A 2D render target with one level that shaders read as it is. No upload can change it while a draw waits. */
static GLuint post_input(const d3d_device *d, int slot, uint32_t filter)
{
    const uint32_t *ss = d->st.ss[slot];
    const d3d_texture *t = (const d3d_texture *)d->st.textures[slot];
    if (!t || !t->gl || t->target != GL_TEXTURE_2D || t->levels != 1 || !t->fmt || t->fmt->depth || TEX_RT(t)->rt_native || TEX_RT(t)->rt_mip_skip ||
        !(t->usage & D3DUSAGE_RENDERTARGET) || (t->usage & D3DUSAGE_AUTOGENMIPMAP) || ss[1] != 3 || ss[2] != 3 || ss[5] != filter || ss[6] != filter || ss[11]) return 0;
    return t->gl;
}

static int post_plain(const d3d_device *d)
{
    const uint32_t *rs = d->st.rs;
    return !rs[7] && !rs[52] && !rs[27] && !rs[15] && !rs[152] && rs[22] == 1 && covers_target(d, d->rt[0]);
}

static int post_same_size(const d3d_surface *a, const d3d_texture *t) { return t && a->width == t->width && a->height == t->height; }

/* 1: noted, must not be drawn. */
static int post_take(d3d_device *d, uint32_t primitive, uint32_t start_vertex, uint32_t vertex_count, int indexed, uint32_t base_vertex,
    uint32_t start_index, const void *up_vertices, const void *up_indices)
{
    d3d_shader *ps = (d3d_shader *)d->st.ps, *vs = (d3d_shader *)d->st.vs;
    if (post_busy) return 0;
    uint32_t kind = ps ? pass_kind(ps) & (PASS_COMPOSITE | PASS_TONE | PASS_GRADE | PASS_HUD) : 0;
    if (!kind || !(post_now | gles_post)) { post_before_draw(d); return 0; }
    post_option(d);
    if (kind & PASS_COMPOSITE) {
        post_flush(NULL);
        post_make();                   /* nothing in a usual frame: the scene was overwritten, the last composite is LOST */
        post_now = post_off ? 0 : gles_post & 7;
        /* Spatial filtering needs the tone-mapped input, on both views and every quality. */
        if (ss_boa_get(BOA_AA) || ss_boa_get(BOA_SHARPEN)) post_now &= ~POST_GRADE;
        if (!(post_now & POST_COMPOSITE)) post_now &= ~POST_GRADE;
        static unsigned epoch, said;
        int other = post_comp.state && post_comp.tex != post_name(d->rt[0]);       /* its last composite cannot be followed any longer */
        if (epoch != race_epoch(d) || d->frame - post_last > 30u || other) {
            post_watch = post_watch_frames;
            if (post_now && said < 16) { ++said; void_log("[post] frame %u: %d frames as the game draws them%s", d->frame, post_watch, other ? ", another composite" : ""); }
        } else if (post_watch > 0 && d->frame != post_last) --post_watch;
        epoch = race_epoch(d);
        post_last = d->frame;
        post_real = (post_now & POST_COMPOSITE) && post_watch > 0;
    }
    extern uint32_t void_input_horizon_bits(void);
    d3d_surface *to = d->rt[0];
    GLuint name = post_name(to);
    if (!post_now || !vs || primitive != 4 || vertex_count != 6 || up_vertices || up_indices || !name || d->rt[1] || d->rt[2] || d->rt[3] ||
        ui_surface(d, to) != to || to->container->target != GL_TEXTURE_2D || to->container->levels != 1 || (void_input_horizon_bits() & 0x7FFFFFFFu) ||
        d3d_gl_query_open || !d3d_rt_threaded() || tracing(d) || d->frame == trace_pixel_frame || depth_trace_remaining || drawid_enabled) {
        post_before_draw(d);
        return 0;
    }
    if ((kind & PASS_COMPOSITE) && (post_now & POST_COMPOSITE)) {
        GLuint scene = post_input(d, 10, 1), part = post_input(d, 11, 2);
        if (scene && part && pass_kind(vs) & PASS_QUAD && post_plain(d) && !d->st.rs[194] && to->format == 113 && post_same_size(to, (const d3d_texture *)d->st.textures[10]) &&
            scene != name && part != name && post_quad(d, &post_c, indexed, start_vertex, base_vertex, start_index) &&
            post_rect(d, &post_c, to->width, to->height, 1) && post_ready(0) && post_ready(1) && (!(post_now & POST_GRADE) || post_ready(2))) {
            post_state_note(&post_c, d);
            post_c.rt = to;
            post_scene = scene; post_part = part;
            post_exposure = post_bloom = 0;
            if (post_half.state) post_half.state = POST_LOST;
            if (post_quarter.state) post_quarter.state = POST_LOST;
            if (post_ldr.state) post_ldr.state = POST_LOST;
            post_comp = (post_texture){ name, to, POST_VIRT };
            post_copies = post_tone_taken = post_grade_taken = 0;
            post_update();
            if (post_real) return 0;
            surface_written(to);
            if (++post_frames == 1 || post_frames == 1000)
                void_log("[post] passes %d: %llu composites left out, %llu frames made after all, %llu HUD passes joined", post_now,
                    (unsigned long long)post_frames, (unsigned long long)post_made, (unsigned long long)post_flushed);
            return 1;
        }
    }
    if ((kind & PASS_TONE) && post_comp.state == POST_VIRT && post_copies == 3 && !post_tone_taken && pass_kind(vs) & PASS_QUAD_PAIRS) {
        GLuint picture = post_input(d, 10, 1), exposure = post_input(d, 11, 1), bloom = post_input(d, 12, 2);
        if (picture == post_comp.tex && exposure && bloom && exposure != name && bloom != name && post_plain(d) && d->st.rs[194] && !gles_srgb_legacy() &&
            to->format == 21 && to->fmt->internal == GL_RGBA8 && (d->st.rs[168] & 15) == 15 && post_same_size(to, (const d3d_texture *)d->st.textures[10]) &&
            post_quad(d, &post_t, indexed, start_vertex, base_vertex, start_index) && post_rect(d, &post_t, to->width, to->height, 2)) {
            post_state_note(&post_t, d);
            post_t.rt = to;
            post_exposure = exposure; post_bloom = bloom;
            post_tone_taken = 1;
            if (post_now & POST_GRADE) post_ldr = (post_texture){ name, to, POST_VIRT };
            else if (!post_real) post_draw(1, to, NULL);
            post_update();
            if (post_real) return 0;
            surface_written(to);
            return 1;
        }
    }
    if ((kind & PASS_GRADE) && post_real) {
        if (post_ldr.state == POST_VIRT && post_input(d, 10, 2) == post_ldr.tex) { post_grade_taken = 1; return 0; }
    } else if ((kind & PASS_GRADE) && !post_items && (post_now & (POST_GRADE | POST_HUD)) && pass_kind(vs) & PASS_QUAD_GRADE) {
        GLuint picture = post_input(d, 10, 2), table = post_input(d, 11, 2);
        int merged = (post_now & POST_GRADE) && post_ldr.state == POST_VIRT && picture == post_ldr.tex && post_tone_taken;
        if (picture && table && picture != name && table != name && post_plain(d) && !d->st.rs[194] && to->format == 21 && to->fmt->internal == GL_RGBA8 &&
            (d->st.rs[168] & 7) == 7 && post_same_size(to, (const d3d_texture *)d->st.textures[10]) && (merged || post_ldr.state != POST_VIRT) &&
            post_quad(d, &post_item[0], indexed, start_vertex, base_vertex, start_index) && post_rect(d, &post_item[0], to->width, to->height, 1)) {
            post_state_note(&post_item[0], d);
            post_item[0].rt = to;
            post_item[0].swapped = NULL; post_item[0].swapped_gl = 0;
            post_merged = merged;
            post_grade_taken |= merged;
            post_table = table; post_final = name;
            post_items = 1;
            if (!merged) { post_item[0].swapped = (d3d_texture *)d->st.textures[10]; post_item[0].swapped_gl = picture; }
            surface_written(to);
            post_update();
            if (!(post_now & POST_HUD)) post_flush(d->ds);
            return 1;
        }
    }
    if ((kind & PASS_HUD) && post_items && post_items < POST_ITEMS && name == post_final && (post_now & POST_HUD) && pass_kind(vs) & PASS_QUAD_HUD && !d->st.rs[7] && !d->st.rs[52]) {
        d3d_texture *hud = (d3d_texture *)d->st.textures[10];
        post_note *n = &post_item[post_items];
        if (hud && hud->gl && hud->gl != name && hud->target == GL_TEXTURE_2D && hud->levels == 1 && hud->format == 21 && (hud->usage & D3DUSAGE_RENDERTARGET) && !TEX_RT(hud)->rt_native &&
            post_quad(d, n, indexed, start_vertex, base_vertex, start_index)) {
            post_state_note(n, d);
            n->rt = to;
            n->swapped = hud; n->swapped_gl = hud->gl;
            ++post_items;
            surface_written(to);
            post_update();
            return 1;
        }
    }
    post_before_draw(d);
    return 0;
}

/* 1: noted or carried out here. */
static int post_blit(d3d_surface *src, const uint32_t *sr, d3d_surface *dst, const uint32_t *dr, uint32_t filter)
{
    if (post_busy || (!post_bits && gles_post <= 0)) return 0;
    GLuint from = post_name(src), to = post_name(dst);
    if (post_comp.state == POST_VIRT && post_copies < 3 && from && to && filter >= 2 && src->format == 113 && dst->format == 113 &&
        from == (post_copies == 0 ? post_comp.tex : post_copies == 1 ? post_half.tex : post_quarter.tex) &&
        src->width == 2 * dst->width && src->height == 2 * dst->height && covers_surface(sr, src) && covers_surface(dr, dst) &&
        dst->container->levels == 1 && dst->container->target == GL_TEXTURE_2D && to != post_scene && to != post_part) {
        if (post_copies == 0) post_half = (post_texture){ to, dst, POST_VIRT };
        else if (post_copies == 1) post_quarter = (post_texture){ to, dst, POST_VIRT };
        ++post_copies;
        if (post_real) { post_update(); return 0; }
        if (post_copies == 3) post_draw(0, dst, NULL);
        surface_written(dst);
        post_update();
        return 1;
    }
    if (post_twin.src && src == post_twin.src && dst != src && dst != post_twin.dst) {      /* both hold it, one of them really */
        post_touch(from, 0);
        post_touch(to, 1);
        post_busy = 1;
        gl_blit(post_twin.dst, sr, dst, dr, filter);
        post_busy = 0;
        return 1;
    }
    if (post_twin.src && dst == post_twin.src && covers_surface(dr, dst)) { post_twin.src = NULL; post_update(); }
    post_twin_touch(src, 0);
    post_twin_touch(dst, 1);
    post_touch(from, 0);
    post_touch(to, 1);
    return (gles_post & POST_COMPOSITE) && !d3d_gl_post_held && !post_off && src->format == 113 && dst->format == 113 && src->width == dst->width &&
        src->height == dst->height && covers_surface(sr, src) && covers_surface(dr, dst) && post_swap_names(src, dst);
}

/* The HUD texture is cleared for its second use while the first still waits: it goes on with another GL texture. */
static int post_swap(d3d_texture *t)
{
    GLint held[4];
    if (post_spare && (post_spare_w != t->width || post_spare_h != t->height)) {
        d3d_gl_forget_texture(post_spare);
        glDeleteTextures(1, &post_spare);
        post_spare = 0;
    }
    if (!post_spare) {
        while (glGetError() != GL_NO_ERROR) {}
        d3d_gl_upload_unit();
        glBindTexture(GL_TEXTURE_2D, t->gl);
        for (unsigned i = 0; i < 4; ++i) glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R + i, &held[i]);
        glGenTextures(1, &post_spare);
        glBindTexture(GL_TEXTURE_2D, post_spare);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, (GLsizei)t->width, (GLsizei)t->height);
        for (unsigned i = 0; i < 4; ++i) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R + i, held[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        unit_tex[upload_unit] = 0;
        if (glGetError() != GL_NO_ERROR) {
            glDeleteTextures(1, &post_spare);
            post_spare = 0;
            return 0;
        }
        post_spare_w = t->width; post_spare_h = t->height;
    }
    GLuint name = t->gl;
    t->gl = post_spare;
    post_spare = name;
    RDEV->fbo_dirty = 1;
    return 1;
}

static void post_before_clear(d3d_device *d, uint32_t count, uint32_t flags)
{
    if (post_busy || !post_bits) return;
    d3d_surface *s = d->rt[0];
    GLuint name = post_name(s);
    if (post_twin.src && s == post_twin.src && (flags & 1u) && !count && covers_target(d, s)) { post_twin.src = NULL; post_update(); }     /* the usual end */
    if (post_items > 1 && name && (flags & 1u) && !count && !d->rt[1]) {
        int uses = 0;
        for (int i = 1; i < post_items; ++i) uses += post_item[i].swapped_gl == name;
        /* One spare: the texture waiting under it must not be handed out again. */
        int spare_waits = 0;
        for (int i = 1; i < post_items; ++i) spare_waits += post_spare && post_item[i].swapped_gl == post_spare;
        if (uses && !spare_waits && covers_target(d, s) && s->container->target == GL_TEXTURE_2D && s->container->levels == 1 && s->format == 21 &&
            s->fmt->internal == GL_RGBA8 && post_swap(s->container)) {
            post_index();              /* the texture has another name now, and may be freed under it */
            return;
        }
    }
    if (post_items && name == post_final) { post_flush(d->ds); return; }
    if (flags & 1u) for (int i = 0; i < 4; ++i) if (d->rt[i]) post_twin_touch(d->rt[i], 1), post_touch(post_name(d->rt[i]), 1);
}

int d3d_gl_post_waits(void (*fn)(void *));
/* Before a record that is neither a draw nor one of those that look after this file themselves (d3d9_thread.c). A quiet
 * one reads and changes no texture and frees nothing that is noted; before any other the textures left out become real. */
void d3d_gl_post_settle(void (*fn)(void *))
{
    if (post_items) post_flush(NULL);
    if (d3d_gl_post_waits(fn) == 2 && !post_open()) return;
    if (post_twin.src) {
        static unsigned said;
        if (said < 6) {
            void_log("[post] frame %u: the record function at d3d_gl_post_settle%+ld asks for the copied scene", RDEV->frame, (long)((intptr_t)fn - (intptr_t)d3d_gl_post_settle));
            ++said;
        }
        post_twin_make();
        if (!d3d_gl_post_held) return;
    }
    static unsigned logged;
    if (!post_real && logged < 6) {
        void_log("[post] frame %u: the record function at d3d_gl_post_settle%+ld makes them real", RDEV->frame, (long)((intptr_t)fn - (intptr_t)d3d_gl_post_settle));
        ++logged;
    }
    post_make();
}

static void scene_before_upload(GLuint tex);
/* Before an upload changes a texture (d3d9_resource.c). */
void d3d_gl_before_upload(GLuint tex)
{
    if (!post_busy) post_touch(tex, 1);
    card_texture_written(tex);
    if (tex && tex == depth_feedback_source) depth_feedback_valid = 0;
    if (tex && tex == depth_moved) depth_moved = 0;
    stencil_forget(tex);
    scene_before_upload(tex);
}

/* A surface goes while its texture may stay: nothing noted may name it any longer. */
void d3d_gl_post_forget_surface(const d3d_surface *s)
{
    if (!d3d_gl_post_held || post_busy) return;
    if (post_twin.src == s && !s->container) { post_twin.src = NULL; post_update(); }
    if (post_twin.src && (s == post_twin.src || s == post_twin.dst)) post_twin_make();
    int ours = post_c.rt == s || post_t.rt == s || post_comp.s == s || post_half.s == s || post_quarter.s == s || post_ldr.s == s;
    for (int i = 0; i < post_items; ++i) ours |= post_item[i].rt == s;
    if (!ours) return;
    if (post_items) post_flush(NULL);
    post_make();
}

static void post_forget(GLuint tex)
{
    int same = RDEV->frame == post_last;           /* somebody may still read in this frame, as in post_touch */
    if (tex && tex == post_comp.tex) post_last = RDEV->frame - 1000u;      /* new targets (Reset, another race): watch again */
    if (post_busy || !tex || !(post_bits >> (tex & 63u) & 1u)) return;
    if (post_twin.src && tex == post_twin.from) { post_twin.src = NULL; post_update(); }
    if (post_twin.src && tex == post_twin.to) post_twin_make();
    int ours = tex == post_final;
    for (int i = 0; i < post_items; ++i) ours |= post_item[i].swapped_gl == tex || (post_item[i].swapped && post_item[i].swapped->gl == tex);
    if (post_items && (ours || tex == post_scene || tex == post_part || tex == post_exposure || tex == post_bloom || tex == post_table)) post_flush(NULL);
    if ((same || post_open()) && (tex == post_comp.tex || tex == post_half.tex || tex == post_quarter.tex || tex == post_ldr.tex || tex == post_scene ||
        tex == post_part || tex == post_exposure || tex == post_bloom)) post_make();
    post_texture *all[] = { &post_comp, &post_half, &post_quarter, &post_ldr };
    int inputs = d3d_gl_post_held && (tex == post_scene || tex == post_part || tex == post_exposure || tex == post_bloom);
    for (int i = 0; i < 4; ++i) if (all[i]->state && (inputs || all[i]->tex == tex)) all[i]->state = all[i]->tex == tex ? POST_NONE : POST_LOST;
    if (post_comp.state != POST_VIRT) post_lose();      /* the others are made of it */
    post_update();
}

/* Before Present: nothing may wait any longer. The shaders are made in the menus, one per frame. */
static void post_present(d3d_device *d)
{
    if (post_items) post_flush(NULL);
    if (post_open()) post_make();
    if (d->frame >= 120 && d->frame < 120 + POST_PROGRAMS && !post_off && post_option(d)) post_ready((int)(d->frame - 120));
}
