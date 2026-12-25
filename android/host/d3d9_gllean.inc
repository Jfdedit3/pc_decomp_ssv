/* Fewer GL calls in the render thread, same GL state at every draw (userdata option gl-lean, default 1; 0 = every
 * call goes to the driver as before). In a race the Mali phone got about 8000 calls for 660 draws; 672 framebuffer
 * binds, 1068 buffer binds and all pixel-store calls of them set what GL already held.
 * The files that call GL keep the plain GL names: below, the names of binds and fixed-function state become functions
 * that remember what GL holds. The memory follows GL, not D3D, so a clear, blit or present between two draws no
 * longer makes the next draw send its whole state again. "Unknown" (after gl_init, a new window surface, a device
 * destroy) always calls. Included after d3d9_glcensus.inc, so the census counts the calls that are left. */
#ifndef VOID_D3D9_GLLEAN_INC
#define VOID_D3D9_GLLEAN_INC

extern int gl_lean;
void d3d_gl_bind_buffer(GLenum target, GLuint buffer);
void d3d_gl_pixel_store(GLenum name, GLint value);
/* After an upload whose error only goes to the log: one glGetError per batch, at the next draw, blit, read-back,
 * present or storage allocation, so that a later check that decides something never sees an upload's error. */
GLenum d3d_gl_upload_error(void);
void d3d_gl_settle_errors(void);

#ifdef GL_LEAN_OWNER
#define LEAN_UNKNOWN 0xFFFFFFFFu
int gl_lean;
static GLuint lean_draw_fb = LEAN_UNKNOWN, lean_read_fb = LEAN_UNKNOWN, lean_vao = LEAN_UNKNOWN;
static GLuint lean_array = LEAN_UNKNOWN, lean_copy_write = LEAN_UNKNOWN;
static int lean_errors_open;

/* Vertex layouts (OpenGL ES 3.1): one vertex array object per set of attribute formats, streams and divisors. It keeps
 * the formats and enables, so a draw with other buffers or offsets sends one glBindVertexBuffer per stream. */
typedef struct {
    uint32_t key[17];            /* attribute count and instanced streams, then one word per attribute (0 = missing) */
    uint32_t enabled;
    GLuint vao, element;
    struct { GLuint buffer; GLsizei stride; uintptr_t offset; } stream[16];
} vertex_layout;
#define LEAN_LAYOUTS 256u
static vertex_layout *lean_layouts, *lean_layout_last;
static unsigned lean_layout_count;
static uint16_t lean_layout_index[2u * LEAN_LAYOUTS];   /* open addressing, entry number + 1 */
static uint32_t lean_generic_zero, lean_generic_one;    /* attributes whose current value is (0,0,0,1) or (1,1,1,1) */

/* ---- framebuffers: every bind and delete of d3d9_gl.c, d3d9_msaa.inc and d3d9_fsr1.inc */
static void lean_bind_framebuffer(GLenum target, GLuint fb)
{
    int draw = target != GL_READ_FRAMEBUFFER, read = target != GL_DRAW_FRAMEBUFFER;
    if (gl_lean && (!draw || lean_draw_fb == fb) && (!read || lean_read_fb == fb)) return;
    glBindFramebuffer(target, fb);
    if (draw) lean_draw_fb = fb;
    if (read) lean_read_fb = fb;
}

static void lean_delete_framebuffers(GLsizei n, const GLuint *names)
{
    for (GLsizei i = 0; i < n; ++i) {       /* GL binds 0 in place of a deleted one */
        if (lean_draw_fb == names[i]) lean_draw_fb = 0;
        if (lean_read_fb == names[i]) lean_read_fb = 0;
    }
    glDeleteFramebuffers(n, names);
}

/* ---- vertex array objects and buffers */
static void lean_bind_vertex_array(GLuint name)
{
    if (gl_lean && lean_vao == name) return;
    glBindVertexArray(name);
    lean_vao = name;
}

static void lean_delete_vertex_arrays(GLsizei n, const GLuint *names)
{
    for (GLsizei i = 0; i < n; ++i) if (lean_vao == names[i]) lean_vao = 0;
    glDeleteVertexArrays(n, names);
}

void d3d_gl_bind_buffer(GLenum target, GLuint buffer)
{
    GLuint *held = target == GL_ARRAY_BUFFER ? &lean_array : target == GL_COPY_WRITE_BUFFER ? &lean_copy_write : NULL;
    if (held) {
        if (gl_lean && *held == buffer) return;
        *held = buffer;
    }
    glBindBuffer(target, buffer);
}

/* A deleted buffer lives on in every vertex array object that still names it, and its name may come back as another
 * buffer: take it out of all layouts. */
static void lean_forget_buffer(GLuint buffer)
{
    if (lean_array == buffer) lean_array = LEAN_UNKNOWN;
    if (lean_copy_write == buffer) lean_copy_write = LEAN_UNKNOWN;
    for (unsigned i = 0; i < lean_layout_count; ++i) {
        vertex_layout *l = &lean_layouts[i];
        if (l->element == buffer) {
            lean_bind_vertex_array(l->vao);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            l->element = LEAN_UNKNOWN;
        }
        for (GLuint s = 0; s < 16; ++s) if (l->stream[s].buffer == buffer) {
            lean_bind_vertex_array(l->vao);
            glBindVertexBuffer(s, 0, 0, 16);
            l->stream[s].buffer = LEAN_UNKNOWN;
        }
    }
}

/* The deletes of d3d9_gl.c (ring, scratch buffers); d3d9_resource.c calls d3d_gl_forget_buffer itself. */
static void lean_delete_buffers(GLsizei n, const GLuint *names)
{
    if (gl_lean) for (GLsizei i = 0; i < n; ++i) d3d_gl_forget_buffer(names[i]);
    glDeleteBuffers(n, names);
}

static void lean_drop_layouts(void)
{
    for (unsigned i = 0; i < lean_layout_count; ++i) lean_delete_vertex_arrays(1, &lean_layouts[i].vao);
    lean_layout_count = 0;
    lean_layout_last = NULL;
    memset(lean_layout_index, 0, sizeof lean_layout_index);
}

static void lean_attrib4f(GLuint index, int one)
{
    uint32_t bit = 1u << index;
    if (gl_lean && ((one ? lean_generic_one : lean_generic_zero) & bit)) return;
    if (one) glVertexAttrib4f(index, 1, 1, 1, 1);
    else glVertexAttrib4f(index, 0, 0, 0, 1);
    lean_generic_one = one ? lean_generic_one | bit : lean_generic_one & ~bit;
    lean_generic_zero = one ? lean_generic_zero & ~bit : lean_generic_zero | bit;
}

/* A draw may leave the current value of an attribute it read from an array undefined. */
static void lean_after_draw(uint32_t arrays)
{
    lean_generic_one &= ~arrays;
    lean_generic_zero &= ~arrays;
}

/* ---- pixel store and errors */
static GLint lean_pixel[4];
static uint32_t lean_pixel_known;

void d3d_gl_pixel_store(GLenum name, GLint value)
{
    int i = name == GL_UNPACK_ALIGNMENT ? 0 : name == GL_UNPACK_ROW_LENGTH ? 1 : name == GL_UNPACK_IMAGE_HEIGHT ? 2 :
        name == GL_PACK_ALIGNMENT ? 3 : -1;
    if (i >= 0) {
        if (gl_lean && (lean_pixel_known & (1u << i)) && lean_pixel[i] == value) return;
        lean_pixel[i] = value;
        lean_pixel_known |= 1u << i;
    }
    glPixelStorei(name, value);
}

GLenum d3d_gl_upload_error(void)
{
    if (!gl_lean) return glGetError();
    lean_errors_open = 1;
    return GL_NO_ERROR;
}

void d3d_gl_settle_errors(void)
{
    if (!lean_errors_open) return;
    lean_errors_open = 0;
    GLenum error = glGetError();
    static int warned;
    if (error && warned++ < 20) void_log("[gl] error %04X in the texture uploads or draws before this", error);
}

/* ---- fixed-function state */
enum {
    LEAN_DEPTH_FUNC, LEAN_DEPTH_MASK, LEAN_BLEND_FUNC, LEAN_BLEND_OP, LEAN_BLEND_COLOR, LEAN_FRONT_FACE, LEAN_CULL_FACE,
    LEAN_STENCIL_FUNC, LEAN_STENCIL_FUNC_BACK, LEAN_STENCIL_OP, LEAN_STENCIL_OP_BACK, LEAN_STENCIL_MASK, LEAN_SCISSOR,
    LEAN_VIEWPORT, LEAN_DEPTH_RANGE, LEAN_POLYGON_OFFSET, LEAN_CAPS, LEAN_STATES = LEAN_CAPS + 7
};
static uint32_t lean_state[LEAN_STATES][4], lean_state_known;
static uint32_t lean_masks, lean_masks_known;            /* colour masks, a nibble per draw buffer; known: 15 or 0 each */

static int lean_changes(unsigned state, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t *held = lean_state[state], bit = 1u << state;
    if (gl_lean && (lean_state_known & bit) && held[0] == a && held[1] == b && held[2] == c && held[3] == d) return 0;
    held[0] = a; held[1] = b; held[2] = c; held[3] = d;
    lean_state_known |= bit;
    return 1;
}

static uint32_t lean_bits(GLfloat f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static void lean_capability(GLenum cap, uint32_t on)
{
    int i = cap == GL_DEPTH_TEST ? 0 : cap == GL_BLEND ? 1 : cap == GL_CULL_FACE ? 2 : cap == GL_STENCIL_TEST ? 3 :
        cap == GL_SCISSOR_TEST ? 4 : cap == GL_POLYGON_OFFSET_FILL ? 5 : cap == GL_FRAMEBUFFER_SRGB_EXT ? 6 : -1;
    if (i >= 0 && !lean_changes(LEAN_CAPS + (unsigned)i, on, 0, 0, 0)) return;
    if (on) glEnable(cap);
    else glDisable(cap);
}

static void lean_depth_func(GLenum f) { if (lean_changes(LEAN_DEPTH_FUNC, f, 0, 0, 0)) glDepthFunc(f); }
static void lean_depth_mask(GLboolean m) { if (lean_changes(LEAN_DEPTH_MASK, m != 0, 0, 0, 0)) glDepthMask(m); }
static void lean_blend_func(GLenum s, GLenum d) { if (lean_changes(LEAN_BLEND_FUNC, s, d, s, d)) glBlendFunc(s, d); }
static void lean_blend_func_separate(GLenum s, GLenum d, GLenum sa, GLenum da)
{
    if (lean_changes(LEAN_BLEND_FUNC, s, d, sa, da)) glBlendFuncSeparate(s, d, sa, da);
}
static void lean_blend_equation(GLenum e) { if (lean_changes(LEAN_BLEND_OP, e, e, 0, 0)) glBlendEquation(e); }
static void lean_blend_equation_separate(GLenum e, GLenum a)
{
    if (lean_changes(LEAN_BLEND_OP, e, a, 0, 0)) glBlendEquationSeparate(e, a);
}
static void lean_blend_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    if (lean_changes(LEAN_BLEND_COLOR, lean_bits(r), lean_bits(g), lean_bits(b), lean_bits(a))) glBlendColor(r, g, b, a);
}
static void lean_front_face(GLenum f) { if (lean_changes(LEAN_FRONT_FACE, f, 0, 0, 0)) glFrontFace(f); }
static void lean_cull_face(GLenum f) { if (lean_changes(LEAN_CULL_FACE, f, 0, 0, 0)) glCullFace(f); }
/* The renderer sets each side alone; a call for both sides at once only forgets. */
static void lean_stencil_func(GLenum face, GLenum f, GLint ref, GLuint mask)
{
    if (face != GL_FRONT && face != GL_BACK) lean_state_known &= ~(3u << LEAN_STENCIL_FUNC);
    else if (!lean_changes(LEAN_STENCIL_FUNC + (face == GL_BACK), f, (uint32_t)ref, mask, 0)) return;
    glStencilFuncSeparate(face, f, ref, mask);
}
static void lean_stencil_op(GLenum face, GLenum fail, GLenum zfail, GLenum pass)
{
    if (face != GL_FRONT && face != GL_BACK) lean_state_known &= ~(3u << LEAN_STENCIL_OP);
    else if (!lean_changes(LEAN_STENCIL_OP + (face == GL_BACK), fail, zfail, pass, 0)) return;
    glStencilOpSeparate(face, fail, zfail, pass);
}
static void lean_stencil_mask(GLuint m) { if (lean_changes(LEAN_STENCIL_MASK, m, 0, 0, 0)) glStencilMask(m); }
static void lean_scissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (lean_changes(LEAN_SCISSOR, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h)) glScissor(x, y, w, h);
}
static void lean_viewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (lean_changes(LEAN_VIEWPORT, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h)) glViewport(x, y, w, h);
}
static void lean_depth_range(GLfloat n, GLfloat f)
{
    if (lean_changes(LEAN_DEPTH_RANGE, lean_bits(n), lean_bits(f), 0, 0)) glDepthRangef(n, f);
}
static void lean_polygon_offset(GLfloat slope, GLfloat units)
{
    if (lean_changes(LEAN_POLYGON_OFFSET, lean_bits(slope), lean_bits(units), 0, 0)) glPolygonOffset(slope, units);
}

static void lean_color_mask(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    uint32_t m = ((uint32_t)(r != 0) | (uint32_t)(g != 0) << 1 | (uint32_t)(b != 0) << 2 | (uint32_t)(a != 0) << 3) * 0x1111u;
    if (gl_lean && lean_masks_known == 0xFFFFu && lean_masks == m) return;
    glColorMask(r, g, b, a);
    lean_masks = m;
    lean_masks_known = 0xFFFFu;
}

static void lean_color_maski(GLuint i, GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    uint32_t m = (uint32_t)(r != 0) | (uint32_t)(g != 0) << 1 | (uint32_t)(b != 0) << 2 | (uint32_t)(a != 0) << 3;
    uint32_t field = i < 4 ? 15u << (4u * i) : 0;
    if (gl_lean && field && (lean_masks_known & field) && (lean_masks & field) == m << (4u * i)) return;
    color_maski_fn(i, r, g, b, a);
    if (field) { lean_masks = (lean_masks & ~field) | m << (4u * i); lean_masks_known |= field; }
}

/* The masks of a draw: only those of its `count` draw buffers matter; one glColorMask when they are equal. */
static void lean_draw_masks(const uint32_t mask[4], int count)
{
    uint32_t want = mask[0] | mask[1] << 4 | mask[2] << 8 | mask[3] << 12;
    uint32_t care = count >= 1 && count < 4 ? (1u << (4 * count)) - 1u : 0xFFFFu;
    uint32_t wrong = ((want ^ lean_masks) | ~lean_masks_known) & care;
    if (!wrong) return;
    int fields = 0;
    for (int i = 0; i < 4; ++i) fields += (wrong >> (4 * i) & 15u) != 0;
    uint32_t m = mask[0];
    if (fields > 1 && !((want ^ m * 0x1111u) & care)) {
        lean_color_mask((m & 1) != 0, (m & 2) != 0, (m & 4) != 0, (m & 8) != 0);
        return;
    }
    for (GLuint i = 0; i < 4; ++i) if (wrong >> (4u * i) & 15u) {
        m = mask[i];
        lean_color_maski(i, (m & 1) != 0, (m & 2) != 0, (m & 4) != 0, (m & 8) != 0);
    }
}

/* ---- framebuffers found complete, by what they are made of (d3d9_gl.c, target_status) */
typedef struct { uint32_t word[41]; } lean_target_key;
static lean_target_key lean_complete[32];

/* What is bound and set, not what objects hold: the layouts keep their buffers until gl_device_destroy drops them. */
static void lean_forget(void)
{
    lean_draw_fb = lean_read_fb = lean_vao = lean_array = lean_copy_write = LEAN_UNKNOWN;
    lean_pixel_known = lean_state_known = lean_masks_known = 0;
    lean_generic_one = lean_generic_zero = 0;
    memset(lean_complete, 0, sizeof lean_complete);
}

static void lean_init(void)
{
    static int state = -1;
    if (state < 0) {
        const char *text = getenv("SS_GL_LEAN");
        state = !text || !*text || atoi(text) != 0;
        void_log("[gl] lean calls %d", state);
    }
    gl_lean = state;
    lean_forget();
}

#undef glBindFramebuffer
#undef glDeleteFramebuffers
#undef glBindVertexArray
#undef glDeleteVertexArrays
#undef glDeleteBuffers
#undef glEnable
#undef glDisable
#undef glDepthFunc
#undef glDepthMask
#undef glBlendFunc
#undef glBlendFuncSeparate
#undef glBlendEquation
#undef glBlendEquationSeparate
#undef glBlendColor
#undef glFrontFace
#undef glCullFace
#undef glStencilFuncSeparate
#undef glStencilOpSeparate
#undef glStencilMask
#undef glScissor
#undef glViewport
#undef glDepthRangef
#undef glPolygonOffset
#undef glColorMask
#undef color_maski_fn
#define glBindFramebuffer(target, fb) lean_bind_framebuffer(target, fb)
#define glDeleteFramebuffers(n, names) lean_delete_framebuffers(n, names)
#define glBindVertexArray(name) lean_bind_vertex_array(name)
#define glDeleteVertexArrays(n, names) lean_delete_vertex_arrays(n, names)
#define glDeleteBuffers(n, names) lean_delete_buffers(n, names)
#define glEnable(cap) lean_capability(cap, 1)
#define glDisable(cap) lean_capability(cap, 0)
#define glDepthFunc(f) lean_depth_func(f)
#define glDepthMask(m) lean_depth_mask(m)
#define glBlendFunc(s, d) lean_blend_func(s, d)
#define glBlendFuncSeparate(s, d, sa, da) lean_blend_func_separate(s, d, sa, da)
#define glBlendEquation(e) lean_blend_equation(e)
#define glBlendEquationSeparate(e, a) lean_blend_equation_separate(e, a)
#define glBlendColor(r, g, b, a) lean_blend_color(r, g, b, a)
#define glFrontFace(f) lean_front_face(f)
#define glCullFace(f) lean_cull_face(f)
#define glStencilFuncSeparate(face, f, ref, mask) lean_stencil_func(face, f, ref, mask)
#define glStencilOpSeparate(face, fail, zfail, pass) lean_stencil_op(face, fail, zfail, pass)
#define glStencilMask(m) lean_stencil_mask(m)
#define glScissor(x, y, w, h) lean_scissor(x, y, w, h)
#define glViewport(x, y, w, h) lean_viewport(x, y, w, h)
#define glDepthRangef(n, f) lean_depth_range(n, f)
#define glPolygonOffset(slope, units) lean_polygon_offset(slope, units)
#define glColorMask(r, g, b, a) lean_color_mask(r, g, b, a)
#define color_maski_fn(i, r, g, b, a) lean_color_maski(i, r, g, b, a)
#endif

#undef glBindBuffer
#undef glPixelStorei
#define glBindBuffer(target, buffer) d3d_gl_bind_buffer(target, buffer)
#define glPixelStorei(name, value) d3d_gl_pixel_store(name, value)

#endif
