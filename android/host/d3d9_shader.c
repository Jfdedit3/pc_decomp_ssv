/* copied from crashday/android/host/d3d9_shader.c 2026-12-05, adapted for split_second_pc */
/* D3D9 shaders through MojoShader (zlib, revision
 * cf2661bcb55d9a8732e86f79922592d7efdf5383, with marked local PS1.x extensions; built with
 * MOJOSHADER_FLIP_RENDERTARGET and MOJOSHADER_DEPTH_CLIPPING).
 *
 * The generated GLSL ES is upgraded to 3.10 and post-processed here:
 *   - vertex: D3D9's half-pixel rasterization offset (vpHalfPixel), applied
 *     after MojoShader's render-target flip;
 *   - pixel: the fixed-function alpha test (GLES has none) as a uniform test
 *     before every return from main.
 * D3DCOLOR inputs are swizzled by MojoShader itself (MOJOSHADER_swizzle), so a
 * vertex shader is compiled per BGRA-input mask. */
#define _GNU_SOURCE                    /* cpu_set_t, gettid */
#include "d3d9_internal.h"
#include "ss_boa.h"
#include "d3d9_thread.inc"
#include "cdr_renderer.h"
#include "d3d9_glcensus.inc"
#include "d3d9_gllean.inc"
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include "d3d9_def_arrays.inc"

static void_com_class shader_class_vs, shader_class_ps;
static void forget_shader(d3d_shader *shader);
static void pack_forget_shader(d3d_shader *s);   /* d3d9_progpack.inc */
static void run_shader_created(void *args);

void d3d_ff_forget_source(const char *src);

static void free_shader(d3d_shader *s)
{
    if (s->gl_plain) glDeleteShader(s->gl_plain);
#ifndef CRASHDAY_STOCK_SHADERS
    if (s->parse) MOJOSHADER_freeParseData(s->parse);
#endif
    if (s->owns_bytes) free(s->bytecode);
    free(s->parse_code);
    if (s->owns_bytes && !s->lib) free(s->source);
    free(s);
}

static void run_shader_destroy(void *args)
{
    d3d_shader *s = *(d3d_shader **)args, *first = s->same;
    if (first && first != s) {             /* the programs are the first one's */
        free_shader(s);
        if (--first->copies || !first->gone) return;
        s = first;
    } else if (s->copies) {
        s->gone = 1;
        return;
    }
    forget_shader(s);
    pack_forget_shader(s);
    d3d_ff_forget_source(s->source);
    free_shader(s);
}

static void shader_destroy(void_com_object *o)
{
    d3d_shader *s = (d3d_shader *)o;
    /* The conversion cache entry goes now, in the releasing thread, not in
     * run_shader_destroy: d3d_rt_call only queues, and Create*Shader looks the
     * cache up in the game thread. A Create of the same bytecode between this
     * Release and the render thread's destroy (Change Event: the old
     * AppGfx::cRenderer releases its shaders, the next one creates them again)
     * got the dying object back, with the guest wrapper void_com_release has
     * just freed, and every later bind trapped on a released object (exit 70). */
    extern void cdr_convert_forget(void *object);
    cdr_convert_forget(s);
    d3d_rt_call(run_shader_destroy, &s, sizeof s);
}

#include "cdr_shaderlib.h"
char *cdr_insert_before(const char *src, const char *anchor, const char *text);
char *cdr_patch_source(const char *original, int pixel, int major);
int alpha_test_mode(const uint32_t *rs);
char *alpha_test_source(const char *src, int mode);
uint32_t d3d_gl_srgb_key(d3d_device *d);

#include "d3d9_srgb.inc"

#include "cdr_shader_create.inc"

static int shader_type_ok(const d3d_shader *s, int pixel) { return s && s->pixel == pixel; }

COM_METHOD(shd, QueryInterface, 3)
{
    d3d_shader *s = (d3d_shader *)void_com_host(THIS_);
    if (void_guid_equal(ARG(1), s->pixel ? IID_IDirect3DPixelShader9 : IID_IDirect3DVertexShader9) ||
        void_guid_equal(ARG(1), IID_IUnknown)) {
        void_com_addref(&s->com); MEM32(ARG(2)) = THIS_; return 0;
    }
    MEM32(ARG(2)) = 0;
    return E_NOINTERFACE_;
}
COM_METHOD(shd, AddRef, 1) { return void_com_addref((void_com_object *)void_com_host(THIS_)); }
COM_METHOD(shd, Release, 1) { return void_com_release((void_com_object *)void_com_host(THIS_)); }
COM_METHOD(shd, GetDevice, 2)
{
    d3d_shader *s = (d3d_shader *)void_com_host(THIS_);
    void_com_addref(&s->dev->com);
    MEM32(ARG(1)) = s->dev->com.guest;
    return D3D_OK;
}
COM_METHOD(shd, GetFunction, 3)
{
    d3d_shader *s = (d3d_shader *)void_com_host(THIS_);
    if (ARG(1) && s->size) memcpy(GPTR(ARG(1)), s->bytecode, s->size);
    MEM32(ARG(2)) = s->size;
    return D3D_OK;
}
static const void_fn shader_methods[] = { shd_QueryInterface, shd_AddRef, shd_Release, shd_GetDevice, shd_GetFunction };
static void_com_class shader_class_vs = { "IDirect3DVertexShader9", 5, shader_methods, 0 };
static void_com_class shader_class_ps = { "IDirect3DPixelShader9", 5, shader_methods, 0 };

int d3d_is_shader_object(const void_com_object *o, int pixel)
{
    return o && o->cls == (pixel ? &shader_class_ps : &shader_class_vs);
}

uint32_t d3d_wrap_shader(d3d_shader *s)
{
    if (!s) return 0;
    /* A cached mod shader is the same host object. Wrapping it again would
     * allocate a second guest and orphan the one Create*Shader already returned.
     * The first wrap leaves refs at 1; this addref is the second owner's count. */
    if (s->com.guest) {
        void_com_addref(&s->com);
        return s->com.guest;
    }
    uint32_t guest = void_com_wrap(&s->com, s->pixel ? &shader_class_ps : &shader_class_vs, 0);
    s->com.destroy = shader_destroy;
    /* After the first reference: a full command ring lets other guest threads run in here, and one of them may
     * get this object from the conversion cache, draw with it and release it. */
    d3d_shader_created(s);
    return guest;
}

/* ------------------------------------------------------------- programs */
typedef struct { int type, index, count; } umap_t;

#include "d3d9_linkfail.inc"

typedef struct program {
    /* What every draw reads comes first and close together; the constant maps (6 KB) are at the end. */
    struct program *next;
    d3d_shader *vs, *ps;          /* either may be NULL: a generated fixed-function half stands in */
    uint32_t bgra_mask;
    uint32_t ff_id;               /* the generated half (d3d9_ff.c), 0 for none */
    int alpha_mode;
    uint32_t srgb_key;
    GLuint gl;
    link_failure *failure;
    uint32_t lod_mask;            /* samplers with a lod_skip uniform */
    uint32_t uploaded_generation;
    int drawn;
    int attr_count;
    uint32_t vs_sampler_mask, ps_sampler_mask;
    int vs_map_count, ps_map_count;
    int vs_f_count, vs_i_count, vs_b_count, ps_f_count, ps_i_count, ps_b_count;
    GLint loc_vs_f, loc_vs_i, loc_vs_b, loc_ps_f, loc_ps_i, loc_ps_b;
    GLint loc_flip, loc_half, loc_alpha_func, loc_alpha_ref, loc_roll, loc_vpos, loc_boa_strength;
    float last_half[2];
    uint32_t roll_bits;           /* horizon angle bits uploaded to portRoll; 0xFFFFFFFF: none yet */
    int last_alpha_func;
    float last_alpha_ref;
    float last_vpos;                  /* target height in vposFlip, -1: not sent yet */
    float *vs_f, *ps_f;           /* what the GL program holds (GL starts uniforms at zero, as calloc does) */
    int32_t *vs_i, *ps_i, *vs_b, *ps_b;
    GLint *vs_f_loc, *ps_f_loc;   /* element locations, queried on first use (-2: not yet) */
    int attr_usage[16], attr_index[16];
    int ps_sampler_type[16], vs_sampler_type[4];
    GLint lod_skip_loc[20];
    float lod_skip_value[20];
    GLuint vs_gl, ps_gl;
    int owns_vs, owns_ps;
    umap_t vs_map[256], ps_map[256];
} program_t;

static program_t *programs[4096];
static d3d_shader *mask_vs;
static const void *mask_decl;
static uint32_t cached_mask;
static int mask_valid;
static uint32_t decl_epoch = 1;        /* another one when a declaration's address may come again */
static program_t *current_program;
static int link_cached_only;           /* link_program: give up instead of compiling (d3d9_progpack.inc) */

static program_t **program_slot(const d3d_shader *vs, const d3d_shader *ps, uint32_t mask, uint32_t ff_id, int alpha_mode,
    uint32_t srgb_key)
{
    /* Pointer alignment must not collapse the buckets when the key changes. */
    uint64_t key = ((uint64_t)(uintptr_t)vs >> 4) ^
        (((uint64_t)(uintptr_t)ps >> 4) * UINT64_C(0x9e3779b97f4a7c15));
    key ^= (uint64_t)mask * 31u + (uint64_t)ff_id * 7u + (uint32_t)alpha_mode * 13u;
    key ^= (uint64_t)srgb_key * UINT64_C(0x517cc1b727220a95);
    key ^= key >> 33; key *= UINT64_C(0xff51afd7ed558ccd); key ^= key >> 33;
    return &programs[(unsigned)key & 4095u];
}

static int program_is(const program_t *p, const d3d_shader *vs, const d3d_shader *ps, uint32_t mask, uint32_t ff_id,
    int alpha_mode, uint32_t srgb_key)
{
    return p->vs == vs && p->ps == ps && p->bgra_mask == mask && p->ff_id == ff_id && p->alpha_mode == alpha_mode &&
        p->srgb_key == srgb_key;
}
uint32_t d3d_constant_generation = 1;
int d3d_program_fresh;                 /* the next draw is the first one of its program (d3d9_gl.c) */

static void destroy_program(program_t *p)
{
    if (current_program == p) { glUseProgram(0); current_program = NULL; }
    if (p->gl) { d3d_ff_forget_program(p->gl); glDeleteProgram(p->gl); }
    if (p->owns_vs && p->vs_gl) glDeleteShader(p->vs_gl);
    if (p->owns_ps && p->ps_gl) glDeleteShader(p->ps_gl);
    free(p->vs_f); free(p->ps_f);
    free(p->vs_i); free(p->ps_i);
    free(p->vs_b); free(p->ps_b);
    free(p->vs_f_loc); free(p->ps_f_loc);
    free(p);
}

static void forget_shader(d3d_shader *shader)
{
    if (mask_vs == shader) mask_valid = 0;
    for (int i = 0; i < 4096; ++i) {
        program_t **slot = &programs[i];
        while (*slot) {
            program_t *p = *slot;
            if (p->vs == shader || p->ps == shader) { *slot = p->next; destroy_program(p); }
            else slot = &p->next;
        }
    }
}

static void pack_programs_dropped(void);
void d3d_shader_reset(void)
{
    for (int i = 0; i < 4096; ++i) {
        while (programs[i]) {
            program_t *p = programs[i];
            programs[i] = p->next;
            destroy_program(p);
        }
    }
    current_program = NULL;
    mask_valid = 0;
    pack_programs_dropped();
    link_failure_reset();
    ++d3d_constant_generation;
}

/* Compiling and linking wait on the driver's compiler for tens of
 * milliseconds a program: other guest threads (FMOD's mixer) run meanwhile. */
static unsigned cache_compiles, cache_hits, cache_misses;
/* Patch both pretranslated library and runtime MojoShader GLSL at compilation.
 * Implicit LOD/bias already uses derivatives of the reduced texture dimensions;
 * only absolute LOD needs an offset. */
static char *lod_source(const char *source)
{
    if (!strstr(source, "Lod(")) return NULL;
    const char *main = strstr(source, "void port_srgb_main(");
    if (!main) main = strstr(source, "void main(");
    if (!main) return NULL;
    size_t n = strlen(source), cap = n * 2 + 65536;
    char *out = malloc(cap), *body = malloc(cap);
    if (!out || !body) { free(out); free(body); return NULL; }
    size_t used = 0, defs = 0;
    char declarations[32768] = "";
    unsigned seen[20] = {0};
    const char *q = main;
    while (*q) {
        const char *names[] = { "texture2DLod", "texture3DLod", "textureCubeLod", "textureLod" };
        int matched = 0;
        for (unsigned k = 0; k < 4; ++k) {
            size_t len = strlen(names[k]);
            if (strncmp(q, names[k], len) || q[len] != '(') continue;
            const char *arg = q + len + 1;
            while (*arg == ' ') ++arg;
            char stage[3] = {0}; unsigned slot; int consumed = 0;
            if (sscanf(arg, "%2[vp]s_s%u%n", stage, &slot, &consumed) != 2 || !consumed) continue;
            int vertex = stage[0] == 'v';
            if (slot >= (vertex ? 4u : 16u)) continue;
            const char *comma = arg + consumed;
            while (*comma == ' ') ++comma;
            if (*comma != ',') continue;
            unsigned index = vertex ? 16 + slot : slot;
            /* Resolve generic textureLod's sampler type from its declaration. */
            char sampler[32], decl[64];
            snprintf(sampler, sizeof sampler, "%cs_s%u", vertex ? 'v' : 'p', slot);
            const char *type = k == 1 ? "sampler3D" : k == 2 ? "samplerCube" : "sampler2D";
            if (k == 3) {
                snprintf(decl, sizeof decl, "samplerCube %s", sampler);
                if (strstr(source, decl)) type = "samplerCube";
                snprintf(decl, sizeof decl, "sampler3D %s", sampler);
                if (strstr(source, decl)) type = "sampler3D";
            }
            if (!seen[index]++) defs += (size_t)snprintf(declarations + defs, sizeof declarations - defs,
                "uniform float lod_skip_%u;\nvec4 port_lod_%u(%s s, %s c, float l) { return textureLod(s,c,max(l-lod_skip_%u,0.0)); }\n",
                index, index, type, !strcmp(type,"sampler2D") ? "vec2" : "vec3", index);
            used += (size_t)snprintf(body + used, cap - used, "port_lod_%u(", index);
            q += len + 1; matched = 1; break;
        }
        if (!matched) body[used++] = *q++;
    }
    body[used] = 0;
    snprintf(out, cap, "%.*s%s%s", (int)(main-source), source, declarations, body);
    free(body);
    return out;
}

static GLuint compile(GLenum type, const char *source)
{
    ++cache_compiles;
    uint64_t start = void_perf_now_ns();
    GLuint sh = glCreateShader(type);
    if (!sh) return 0;
    char *adjusted = lod_source(source);
    d3d_gl_shader_source(sh, adjusted ? adjusted : source);
    free(adjusted);
    d3d_rt_wait_begin();
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    d3d_rt_wait_end();
    void_perf_add(VOID_PERF_SHADER_COMPILE, void_perf_now_ns() - start, 0);
    if (!ok) {
        char log[2048] = "";
        glGetShaderInfoLog(sh, sizeof log, NULL, log);
        void_log("[d3d9] GLSL compile failed: %s", log);
        /* The complete final sources are logged once by link_program. */
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static void append_uniform_range(umap_t *map, int *length, int type, int index, int count)
{
    if (*length) {
        umap_t *previous = &map[*length - 1];
        if (previous->type == type && previous->index + previous->count == index) {
            previous->count += count;
            return;
        }
    }
    map[(*length)++] = (umap_t){type, index, count};
}

static void build_map_lib(const cdr_lib_shader *lib, umap_t *map, int *map_count, int *fc, int *ic, int *bc)
{
    *map_count = *fc = *ic = *bc = 0;
    for (unsigned i = 0; i < lib->nuni; ++i) {
        const cdr_lib_uni *u = &lib->uni[i];
        if (u->constant) continue;
        int count = u->count ? u->count : 1;
        append_uniform_range(map, map_count, u->type, u->reg, count);
        if (u->type == MOJOSHADER_UNIFORM_FLOAT) *fc += count;
        else if (u->type == MOJOSHADER_UNIFORM_INT) *ic += count;
        else *bc += count;
    }
}

static void build_map(const MOJOSHADER_parseData *pd, umap_t *map, int *map_count, int *fc, int *ic, int *bc)
{
    *map_count = *fc = *ic = *bc = 0;
    for (int i = 0; i < pd->uniform_count; ++i) {
        const MOJOSHADER_uniform *u = &pd->uniforms[i];
        if (u->constant) continue;
        int count = u->array_count ? u->array_count : 1;
        append_uniform_range(map, map_count, u->type, u->index, count);
        if (u->type == MOJOSHADER_UNIFORM_FLOAT) *fc += count;
        else if (u->type == MOJOSHADER_UNIFORM_INT) *ic += count;
        else *bc += count;
    }
}

/* The vertex shader variant whose D3DCOLOR inputs are swizzled to RGBA. */
/* Patched GLSL of the vertex shader variant for a BGRA-input mask. */
static char *vertex_source(d3d_shader *vs, uint32_t mask)
{
    if (vs->lib) {
        const char *g = cdr_shader_variant_glsl(vs->lib, mask);
        return g ? strdup(g) : NULL;
    }
#ifdef CRASHDAY_STOCK_SHADERS
    return NULL;
#else
    if (!mask) return strdup(vs->source);
    MOJOSHADER_swizzle swiz[16];
    unsigned n = 0;
    for (int i = 0; i < vs->parse->attribute_count && i < 16; ++i) {
        if (!(mask & (1u << i))) continue;
        swiz[n].usage = vs->parse->attributes[i].usage;
        swiz[n].index = (unsigned)vs->parse->attributes[i].index;
        swiz[n].swizzles[0] = 2; swiz[n].swizzles[1] = 1; swiz[n].swizzles[2] = 0; swiz[n].swizzles[3] = 3;
        ++n;
    }
    const MOJOSHADER_parseData *pd = MOJOSHADER_parse(MOJOSHADER_PROFILE_GLSLES3, "main",
        vs->parse_code ? vs->parse_code : vs->bytecode, vs->parse_code ? vs->parse_size : vs->size,
        swiz, n, NULL, 0, NULL, NULL, NULL);
    char *src = NULL;
    if (pd && !pd->error_count) src = cdr_patch_source(pd->output, 0, pd->major_ver);
    if (pd) MOJOSHADER_freeParseData(pd);
    return src;
#endif
}

static GLuint vertex_variant(d3d_shader *vs, uint32_t mask)
{
    if (!mask) {
        if (!vs->gl_plain) vs->gl_plain = compile(GL_VERTEX_SHADER, vs->source);
        return vs->gl_plain;
    }
    char *src = vertex_source(vs, mask);
    GLuint sh = src ? compile(GL_VERTEX_SHADER, src) : 0;
    free(src);
    return sh;
}

/* D3D links a pixel input to a vertex output by semantic even when the
 * vertex shader never writes it; GLSL refuses. A POSITION input reads the
 * clip-space position the vertex shader wrote (before the GL fixups), an
 * unwritten colour reads 1 and anything else 0. Returns the patched sources
 * (NULL when that stage needs no change). */
static void reconcile_varyings(const char *vs_src, const char *ps_src, char **vs_out, char **ps_out)
{
    *vs_out = *ps_out = NULL;
    const char *needle = "in highp vec4 io_";
    char *ps = NULL, *vs = NULL;
    for (const char *p = strstr(ps_src, needle); p; p = strstr(p + 1, needle)) {
        unsigned u, i;
        if (sscanf(p + strlen(needle), "%u_%u", &u, &i) != 2) continue;
        char out_decl[48];
        snprintf(out_decl, sizeof out_decl, "out highp vec4 io_%u_%u;", u, i);
        if (strstr(vs_src, out_decl)) continue;
        if (u == 0 && i == 0 && strstr(vs_src, "gl_Position.y = gl_Position.y * vpFlip;")) {
            const char *base = vs ? vs : vs_src;
            char *a = cdr_insert_before(base, "void main()", "out highp vec4 io_0_0;\n");
            char *b = cdr_insert_before(a, "\tgl_Position.y = gl_Position.y * vpFlip;", "\tio_0_0 = gl_Position;\n");
            free(a);
            free(vs);
            vs = b;
            continue;
        }
        char in_decl[48], constant[80];
        snprintf(in_decl, sizeof in_decl, "in highp vec4 io_%u_%u;", u, i);
        snprintf(constant, sizeof constant, "const highp vec4 io_%u_%u = vec4(%s);", u, i, u == 10 ? "1.0" : "0.0");
        const char *base = ps ? ps : ps_src;
        const char *at = strstr(base, in_decl);
        if (!at) continue;
        size_t head = (size_t)(at - base), len = strlen(base);
        char *next = (char *)malloc(len + strlen(constant) + 1);
        memcpy(next, base, head);
        strcpy(next + head, constant);
        strcat(next, base + head + strlen(in_decl));
        free(ps);
        ps = next;
    }
    *vs_out = vs;
    *ps_out = ps;
}

/* The final GLSL of both stages: malloc'd where a variant or a fix applies, else
 * NULL (the shader's own source). tools/program_pack/generate.py compiles this
 * function and the ones it calls for the PC. */
static int program_texts(d3d_shader *vs, d3d_shader *ps, uint32_t bgra_mask, int alpha_mode, uint32_t srgb_key,
    char **vs_out, char **ps_out)
{
    char *vs_fixed = NULL, *ps_fixed = NULL, *vs_text = NULL;
    if (vs && ps) reconcile_varyings(vs->source, ps->source, &vs_fixed, &ps_fixed);
    int vs_ok = 1;
    if (vs_fixed) {
        /* The same fix applied to the BGRA variant's source. */
        char *variant = vertex_source(vs, bgra_mask), *ignored = NULL;
        if (variant) reconcile_varyings(variant, ps->source, &vs_text, &ignored);
        free(variant); free(ignored); free(vs_fixed);
        vs_ok = vs_text != NULL;
    } else if (vs && bgra_mask) {
        vs_text = vertex_source(vs, bgra_mask);
        vs_ok = vs_text != NULL;
    }
    if (!vs_ok) { free(ps_fixed); return 0; }
    if (ps && alpha_mode != 9) {
        char *variant = alpha_test_source(ps_fixed ? ps_fixed : ps->source, alpha_mode);
        free(ps_fixed);
        ps_fixed = variant;
    }
    if (ps && srgb_key) {
        char *variant = d3d_gl_srgb_source(ps_fixed ? ps_fixed : ps->source, srgb_key);
        free(ps_fixed);
        if (!variant) { free(vs_text); return 0; }
        ps_fixed = variant;
    }
    *vs_out = vs_text;
    *ps_out = ps_fixed;
    return 1;
}

/* d3d9_ff.c */
void d3d_ff_attributes(int *attr_count, int *usage, int *index);
GLuint d3d_ff_vertex_stage(d3d_device *d, const char *ps_source, uint32_t *id);
GLuint d3d_ff_pixel_stage(d3d_device *d, const char *vs_source, uint32_t *id, uint32_t *stage_mask);
void d3d_ff_uniforms(d3d_device *d, GLuint program, int vertex, int pixel);

/* ------------------------------------------------- program binary cache */
/* A program is named by its final GLSL, its attribute bindings and the GL
 * driver; GL_OES_get_program_binary turns the next run's first use of a
 * screen's materials from compile+link into one glProgramBinary call. The
 * files live in programs/ under void_cache_dir() (the folder the app passed
 * to void_files_set_cache at start), one per program.
 *
 * A driver update changes every key, and nothing used to remove the old
 * driver's files: the folder only grew. programs/driver now names the driver
 * the files belong to; when it differs, the first use of the cache removes
 * them all. Above PROGRAM_CACHE_LIMIT the oldest files of the current driver
 * go too, down to PROGRAM_CACHE_KEEP. Only regular files with the names
 * binary_path gives (or their .part) are ever removed. */
#define PROGRAM_CACHE_MAGIC 0x42503548u    /* "H5PB" */
#define PROGRAM_CACHE_LIMIT (512ull << 20)
#define PROGRAM_CACHE_KEEP (384ull << 20)
static int binary_state = -1;              /* -1 unknown, 0 unsupported, 1 usable */
static uint64_t driver_hash;

static uint64_t fnv(uint64_t h, const void *data, size_t n)
{
    const uint8_t *b = (const uint8_t *)data;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

/* binary_path's names: 32 lowercase hex digits, then ".bin" or ".bin.part". */
static int binary_file_name(const char *name)
{
    for (int i = 0; i < 32; ++i)
        if (!((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'a' && name[i] <= 'f'))) return 0;
    return !strcmp(name + 32, ".bin") || !strcmp(name + 32, ".bin.part");
}

typedef struct { char name[48]; uint64_t size; int64_t mtime; } binary_file;

static int binary_file_older(const void *a, const void *b)
{
    int64_t x = ((const binary_file *)a)->mtime, y = ((const binary_file *)b)->mtime;
    return (x > y) - (x < y);
}

/* Once per run, before the first load or store (see the block comment). */
static void binary_housekeeping(const char *programs)
{
    char marker[1200], partial[1210], seen[40] = "", want[40];
    snprintf(marker, sizeof marker, "%s/driver", programs);
    snprintf(want, sizeof want, "%016llx\n", (unsigned long long)driver_hash);
    FILE *f = fopen(marker, "rb");
    int known = f != NULL;
    if (f) { seen[fread(seen, 1, sizeof seen - 1, f)] = 0; fclose(f); }
    int wipe = known && strcmp(seen, want) != 0;
    DIR *d = opendir(programs);
    if (!d) return;
    binary_file *files = NULL;
    size_t count = 0, capacity = 0, removed = 0;
    uint64_t kept = 0, freed = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        struct stat st;
        if (!binary_file_name(e->d_name) || fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) ||
            !S_ISREG(st.st_mode))
            continue;
        if (wipe || strlen(e->d_name) != 36) {     /* the old driver's, or a store cut short */
            if (!unlinkat(dirfd(d), e->d_name, 0)) { ++removed; freed += (uint64_t)st.st_size; }
            continue;
        }
        if (count == capacity) {
            size_t grown = capacity ? capacity * 2 : 256;
            binary_file *more = (binary_file *)realloc(files, grown * sizeof *files);
            if (!more) break;
            files = more;
            capacity = grown;
        }
        snprintf(files[count].name, sizeof files[count].name, "%s", e->d_name);
        files[count].size = (uint64_t)st.st_size;
        files[count].mtime = (int64_t)st.st_mtime;
        kept += files[count++].size;
    }
    if (kept > PROGRAM_CACHE_LIMIT) {
        qsort(files, count, sizeof *files, binary_file_older);
        for (size_t i = 0; i < count && kept > PROGRAM_CACHE_KEEP; ++i)
            if (!unlinkat(dirfd(d), files[i].name, 0)) { kept -= files[i].size; freed += files[i].size; ++removed; }
    }
    closedir(d);
    free(files);
    if (!known || wipe) {
        snprintf(partial, sizeof partial, "%s.part", marker);
        f = fopen(partial, "wb");
        int ok = f && fputs(want, f) >= 0;
        if (f && fclose(f)) ok = 0;
        if (!ok || rename(partial, marker)) unlink(partial);
    }
    if (removed)
        void_log("[d3d9] program cache: removed %u file(s), %.1f MiB (%s); %.1f MiB kept", (unsigned)removed,
                 freed / 1048576.0, wipe ? "driver changed" : "over the limit or unfinished", kept / 1048576.0);
}

static void pack_start(void);
static const char *pack_knows(const uint64_t key[2]);
static int binary_usable(void)
{
    if (binary_state >= 0) return binary_state;
    GLint formats = 0;
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
    const char *dir = void_cache_dir();
    binary_state = formats > 0 && dir && *dir;
    const char *renderer = (const char *)glGetString(GL_RENDERER), *version = (const char *)glGetString(GL_VERSION);
    driver_hash = fnv(1469598103934665603ull, renderer ? renderer : "", renderer ? strlen(renderer) : 0);
    driver_hash = fnv(driver_hash, version ? version : "", version ? strlen(version) : 0);
    if (binary_state) {
        char path[1100];
        snprintf(path, sizeof path, "%s/programs", dir);
        mkdir(path, 0775);
        binary_housekeeping(path);
    }
    void_log("[d3d9] program binaries: %d format(s), cache %s", (int)formats, binary_state ? "on" : "off");
    if (binary_state) pack_start();
    return binary_state;
}

static void binary_path(const uint64_t key[2], char *path, size_t cap)
{
    snprintf(path, cap, "%s/programs/%016llx%016llx.bin", void_cache_dir(),
             (unsigned long long)key[0], (unsigned long long)key[1]);
}

static void program_key_of(uint64_t driver, const char *vs_src, const char *ps_src, const program_t *p, uint64_t key[2])
{
    uint64_t a = driver ^ 0x5851F42D4C957F2Eull, b = driver ^ 0x14057B7EF767814Full;
    const char *parts[2] = { vs_src ? vs_src : "", ps_src ? ps_src : "" };
    for (int i = 0; i < 2; ++i) {
        size_t n = strlen(parts[i]) + 1;
        a = fnv(a, parts[i], n);
        b = fnv(b ^ (uint64_t)n, parts[i], n);
    }
    a = fnv(a, p->attr_usage, sizeof p->attr_usage);
    a = fnv(a, p->attr_index, sizeof p->attr_index);
    b = fnv(b, &p->attr_count, sizeof p->attr_count);
    if (p->srgb_key) b = fnv(b, &p->srgb_key, sizeof p->srgb_key);
    key[0] = a; key[1] = b;
}

static void program_key(const char *vs_src, const char *ps_src, const program_t *p, uint64_t key[2])
{
    program_key_of(driver_hash, vs_src, ps_src, p, key);
}

/* The program from the cache; 0 when absent or refused by the driver. */
static GLuint binary_load(const uint64_t key[2])
{
    char path[1200];
    binary_path(key, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint32_t header[3] = {0, 0, 0};
    void *data = NULL;
    GLuint gl = 0;
    if (fread(header, sizeof header, 1, f) == 1 && header[0] == PROGRAM_CACHE_MAGIC && header[2] && header[2] < (64u << 20) &&
        (data = malloc(header[2])) && fread(data, 1, header[2], f) == header[2]) {
        uint64_t start = void_perf_now_ns();
        gl = glCreateProgram();
        glProgramBinary(gl, (GLenum)header[1], data, (GLsizei)header[2]);
        GLint ok = 0;
        glGetProgramiv(gl, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(gl); gl = 0; }
        void_perf_add(VOID_PERF_PROGRAM_CACHE, void_perf_now_ns() - start, header[2]);
    }
    free(data);
    fclose(f);
    if (!gl) unlink(path);                 /* stale (driver update) or damaged */
    return gl;
}

/* The render thread and the pack builders store. */
static int binary_write(const uint64_t key[2], GLenum format, const void *data, GLsizei written)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    char path[1200], partial[1210];
    binary_path(key, path, sizeof path);
    snprintf(partial, sizeof partial, "%s.part", path);
    pthread_mutex_lock(&lock);
    FILE *f = fopen(partial, "wb");
    uint32_t header[3] = { PROGRAM_CACHE_MAGIC, (uint32_t)format, (uint32_t)written };
    int ok = f && fwrite(header, sizeof header, 1, f) == 1 && fwrite(data, 1, (size_t)written, f) == (size_t)written;
    if (f && fclose(f)) ok = 0;
    if (ok) ok = !rename(partial, path);
    else unlink(partial);
    pthread_mutex_unlock(&lock);
    return ok;
}

static void binary_store(GLuint gl, const uint64_t key[2])
{
    GLint length = 0;
    glGetProgramiv(gl, GL_PROGRAM_BINARY_LENGTH, &length);
    if (length <= 0 || length > (64 << 20)) return;
    void *data = malloc((size_t)length);
    if (!data) return;
    GLenum format = 0;
    GLsizei written = 0;
    glGetProgramBinary(gl, length, &written, &format, data);
    if (written > 0) binary_write(key, format, data, written);
    free(data);
}

static void program_dump(const d3d_shader *vs, const d3d_shader *ps, const program_t *p, const char *vs_text, const char *ps_text);
/* Link vs and ps; a missing one is replaced by the generated shader object
 * ff_gl (named by ff_id), whose samplers are the stages in ff_samplers. */
static program_t *link_program(d3d_shader *vs, d3d_shader *ps, uint32_t bgra_mask, GLuint ff_gl, uint32_t ff_id,
    uint32_t ff_samplers, int alpha_mode, uint32_t srgb_key)
{
    uint64_t began = void_perf_now_ns();
    program_t *p = (program_t *)calloc(1, sizeof *p);
    if (!p) void_fatal("program allocation failed");
    p->vs = vs; p->ps = ps; p->bgra_mask = bgra_mask; p->ff_id = ff_id; p->alpha_mode = alpha_mode;
    p->srgb_key = srgb_key;
    if (vs && vs->lib) {
        p->attr_count = vs->lib->nattr < 16 ? (int)vs->lib->nattr : 16;
        for (int i = 0; i < p->attr_count; ++i) {
            p->attr_usage[i] = vs->lib->attr[i].usage;
            p->attr_index[i] = vs->lib->attr[i].index;
        }
    } else if (vs) {
        const MOJOSHADER_parseData *vpd = vs->parse;
        p->attr_count = vpd->attribute_count < 16 ? vpd->attribute_count : 16;
        for (int i = 0; i < p->attr_count; ++i) {
            p->attr_usage[i] = vpd->attributes[i].usage;
            p->attr_index[i] = vpd->attributes[i].index;
        }
    } else {
        d3d_ff_attributes(&p->attr_count, p->attr_usage, p->attr_index);   /* fixed layout locations */
    }
    char *ps_fixed = NULL, *vs_text = NULL, *ff_text = NULL;
    if (!program_texts(vs, ps, bgra_mask, alpha_mode, srgb_key, &vs_text, &ps_fixed)) {
        uint64_t text_key[2] = {(uint64_t)(uintptr_t)vs ^ ((uint64_t)bgra_mask << 32),
            (uint64_t)(uintptr_t)ps ^ ((uint64_t)srgb_key << 32) ^ ff_id ^ (unsigned)alpha_mode};
        p->failure = link_failure_get(text_key);
        if (link_cached_only) { destroy_program(p); return NULL; }
        p->failure->failed = 1;
        d3d_retry_failed(&p->failure->retry);
        void_log("[d3d9] program text unavailable; draw skipped during cooldown");
        return p;
    }
    if (!vs || !ps) {
        GLint length = 0;
        glGetShaderiv(ff_gl, GL_SHADER_SOURCE_LENGTH, &length);
        if (length > 0 && (ff_text = (char *)malloc((size_t)length))) glGetShaderSource(ff_gl, length, NULL, ff_text);
    }
    const char *vs_final = vs ? (vs_text ? vs_text : vs->source) : ff_text;
    const char *ps_final = ps ? (ps_fixed ? ps_fixed : ps->source) : ff_text;
    uint64_t key[2] = {0, 0};
    int cached = 0, oom = 0;
    GLenum before = GL_NO_ERROR, after = GL_NO_ERROR;
    (void)binary_usable();
    program_key(vs_final, ps_final, p, key);
    if (!link_cached_only) {
        p->failure = link_failure_get(key);
        before = link_errors("before cache/compile");
        oom = before == GL_OUT_OF_MEMORY;
    }
    if (binary_usable() && vs_final && ps_final) {
        program_key(vs_final, ps_final, p, key);
        if ((p->gl = binary_load(key))) cached = 1;
    }
    if (vs_final && ps_final) program_dump(vs, ps, p, vs_final, ps_final);
    if (cached) ++cache_hits; else ++cache_misses;
    if (!cached && link_cached_only) {
        --cache_misses;
        free(vs_text); free(ps_fixed); free(ff_text);
        destroy_program(p);
        return NULL;
    }
    GLenum binary_error = link_cached_only ? GL_NO_ERROR : link_errors("after binary load");
    oom |= binary_error == GL_OUT_OF_MEMORY;
    uint64_t looked = void_perf_now_ns(), compile_done = looked, linked = 0, stored = 0;
    if (!cached) {
        if (!link_failure_retry(p->failure)) goto blocked;
        if (p->failure) ++p->failure->attempts;
        if (vs_text) {
            p->vs_gl = compile(GL_VERTEX_SHADER, vs_text);
            p->owns_vs = 1;
        } else {
            p->vs_gl = vs ? vertex_variant(vs, 0) : ff_gl;
        }
        if (ps_fixed) {
            p->ps_gl = compile(GL_FRAGMENT_SHADER, ps_fixed);
            p->owns_ps = 1;
        } else {
            if (ps && !ps->gl_plain) ps->gl_plain = compile(GL_FRAGMENT_SHADER, ps->source);
            p->ps_gl = ps ? ps->gl_plain : ff_gl;
        }
    }
    compile_done = void_perf_now_ns();
    GLenum compile_error = cached ? GL_NO_ERROR : link_errors("after stages/before link");
    oom |= compile_error == GL_OUT_OF_MEMORY;
    if (!cached && (!p->vs_gl || !p->ps_gl)) goto failed;
    if (!cached) {
        uint64_t start = void_perf_now_ns();
        p->gl = glCreateProgram();
        if (!p->gl) goto failed;
        glAttachShader(p->gl, p->vs_gl);
        glAttachShader(p->gl, p->ps_gl);
        if (vs) {
            for (int i = 0; i < p->attr_count; ++i)
                glBindAttribLocation(p->gl, (GLuint)i,
                    vs->lib ? vs->lib->attr[i].name : vs->parse->attributes[i].name);
        }
        if (binary_state > 0) glProgramParameteri(p->gl, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
        d3d_rt_wait_begin();
        glLinkProgram(p->gl);
        GLint ok = 0;
        glGetProgramiv(p->gl, GL_LINK_STATUS, &ok);
        d3d_rt_wait_end();
        linked = void_perf_now_ns();
        void_perf_add(VOID_PERF_PROGRAM_LINK, linked - start, 0);
        after = link_errors("after link");
        oom |= after == GL_OUT_OF_MEMORY;
        if (!ok) goto failed;
        if (binary_state > 0 && (key[0] | key[1])) binary_store(p->gl, key);
        stored = void_perf_now_ns();
        void_perf_add(VOID_PERF_PROGRAM_STORE, stored - linked, 0);
        void_log("[d3d9] program built in frame %u: %.1f ms = text %.1f, compile and link %.1f, store %.1f; vs=%016llx ps=%016llx mask=%x alpha=%d srgb=%x; %s",
            d3d_rt_device() ? d3d_rt_device()->frame : 0, (stored - began) / 1e6, (looked - began) / 1e6, (linked - looked) / 1e6,
            (stored - linked) / 1e6, (unsigned long long)(vs ? shader_normal_key(vs->bytecode, vs->size) : 0),
            (unsigned long long)(ps ? shader_normal_key(ps->bytecode, ps->size) : 0), bgra_mask, alpha_mode, srgb_key, pack_knows(key));
    }
    free(vs_text); free(ps_fixed); free(ff_text);
    if (!p->failure) p->failure = link_failure_get(key);
    p->failure->failed = p->failure->attempts = 0;
    d3d_retry_success(&p->failure->retry);
    if (!link_cached_only) {
        void_log("[d3d9] program cache totals hit=%u miss=%u source_compiles=%u", cache_hits, cache_misses, cache_compiles);
        void_log("[gl] srgb variant ps=%016llx enc=%x dec=0x%04x",
            (unsigned long long)(ps && ps->lib ? ps->lib->bytecode_key : 0), srgb_key >> 16, srgb_key & 0xffffu);
    }
    glUseProgram(p->gl);
    if (d3d_bind_def_arrays(p->gl,vs)) {
        static unsigned def_logs;
        if (def_logs++<24)
            void_log("[d3d9] DEF arrays initialized vs=%016llX cached=%d",
                     (unsigned long long)vs->code_key,cached);
    }
    p->loc_vs_f = glGetUniformLocation(p->gl, "vs_uniforms_vec4");
    p->loc_vs_i = glGetUniformLocation(p->gl, "vs_uniforms_ivec4");
    p->loc_vs_b = glGetUniformLocation(p->gl, "vs_uniforms_bool");
    p->loc_ps_f = glGetUniformLocation(p->gl, "ps_uniforms_vec4");
    p->loc_ps_i = glGetUniformLocation(p->gl, "ps_uniforms_ivec4");
    p->loc_ps_b = glGetUniformLocation(p->gl, "ps_uniforms_bool");
    p->loc_flip = glGetUniformLocation(p->gl, "vpFlip");
    p->loc_half = glGetUniformLocation(p->gl, "vpHalfPixel");
    p->loc_alpha_func = glGetUniformLocation(p->gl, "vpAlphaFunc");
    p->loc_alpha_ref = glGetUniformLocation(p->gl, "vpAlphaRef");
    p->loc_roll = glGetUniformLocation(p->gl, "portRoll");
    p->loc_vpos = glGetUniformLocation(p->gl, "vposFlip");
    p->loc_boa_strength = glGetUniformLocation(p->gl, "boa_strength");
    p->roll_bits = 0xFFFFFFFFu;
    if (p->loc_flip >= 0) glUniform1f(p->loc_flip, -1.0f);
    p->last_alpha_func = -1;
    p->last_vpos = -1.0f;
    if (vs && vs->lib) build_map_lib(vs->lib, p->vs_map, &p->vs_map_count, &p->vs_f_count, &p->vs_i_count, &p->vs_b_count);
    else if (vs) build_map(vs->parse, p->vs_map, &p->vs_map_count, &p->vs_f_count, &p->vs_i_count, &p->vs_b_count);
    if (ps && ps->lib) build_map_lib(ps->lib, p->ps_map, &p->ps_map_count, &p->ps_f_count, &p->ps_i_count, &p->ps_b_count);
    else if (ps) build_map(ps->parse, p->ps_map, &p->ps_map_count, &p->ps_f_count, &p->ps_i_count, &p->ps_b_count);
    p->vs_f = (float *)calloc((size_t)p->vs_f_count * 4 + 4, sizeof(float));
    p->ps_f = (float *)calloc((size_t)p->ps_f_count * 4 + 4, sizeof(float));
    p->vs_i = (int32_t *)calloc((size_t)p->vs_i_count * 4 + 4, sizeof(int32_t));
    p->ps_i = (int32_t *)calloc((size_t)p->ps_i_count * 4 + 4, sizeof(int32_t));
    p->vs_b = (int32_t *)calloc((size_t)p->vs_b_count + 1, sizeof(int32_t));
    p->ps_b = (int32_t *)calloc((size_t)p->ps_b_count + 1, sizeof(int32_t));
    p->vs_f_loc = (GLint *)malloc(((size_t)p->vs_f_count + 1) * sizeof(GLint));
    p->ps_f_loc = (GLint *)malloc(((size_t)p->ps_f_count + 1) * sizeof(GLint));
    for (int i = 0; i <= p->vs_f_count; ++i) p->vs_f_loc[i] = -2;
    for (int i = 0; i <= p->ps_f_count; ++i) p->ps_f_loc[i] = -2;
    for (unsigned i = 0; i < 20; ++i) {
        char name[32]; snprintf(name, sizeof name, "lod_skip_%u", i);
        p->lod_skip_loc[i] = glGetUniformLocation(p->gl, name);
        if (p->lod_skip_loc[i] >= 0) p->lod_mask |= 1u << i;
    }
    /* Samplers: pixel sampler n -> unit n, vertex sampler n -> unit 16 + n. */
    if (!ps) p->ps_sampler_mask = ff_samplers;
    if (ps && ps->lib) {
        for (unsigned i = 0; i < ps->lib->nsamp; ++i) {
            const cdr_lib_samp *sm = &ps->lib->samp[i];
            GLint loc = glGetUniformLocation(p->gl, sm->name);
            if (loc >= 0 && sm->index < 16) {
                glUniform1i(loc, sm->index);
                p->ps_sampler_mask |= 1u << sm->index;
                p->ps_sampler_type[sm->index] = sm->type;
            }
        }
    }
    for (int i = 0; ps && !ps->lib && i < ps->parse->sampler_count; ++i) {
        const MOJOSHADER_sampler *sm = &ps->parse->samplers[i];
        GLint loc = glGetUniformLocation(p->gl, sm->name);
        if (loc >= 0 && sm->index < 16) {
            glUniform1i(loc, sm->index);
            p->ps_sampler_mask |= 1u << sm->index;
            p->ps_sampler_type[sm->index] = sm->type;
        }
    }
    if (vs && vs->lib) {
        for (unsigned i = 0; i < vs->lib->nsamp; ++i) {
            const cdr_lib_samp *sm = &vs->lib->samp[i];
            GLint loc = glGetUniformLocation(p->gl, sm->name);
            if (loc >= 0 && sm->index < 4) {
                glUniform1i(loc, 16 + sm->index);
                p->vs_sampler_mask |= 1u << sm->index;
                p->vs_sampler_type[sm->index] = sm->type;
            }
        }
    }
    for (int i = 0; vs && !vs->lib && i < vs->parse->sampler_count; ++i) {
        const MOJOSHADER_sampler *sm = &vs->parse->samplers[i];
        GLint loc = glGetUniformLocation(p->gl, sm->name);
        if (loc >= 0 && sm->index < 4) {
            glUniform1i(loc, 16 + sm->index);
            p->vs_sampler_mask |= 1u << sm->index;
            p->vs_sampler_type[sm->index] = sm->type;
        }
    }
    return p;
failed:;
    GLenum tail_error = link_errors("after failed compile/link");
    if (!after) after = tail_error;
    oom |= tail_error == GL_OUT_OF_MEMORY;
    if (!p->failure) { free(vs_text); free(ps_fixed); free(ff_text); destroy_program(p); return NULL; }
    link_failure *f = p->failure;
    f->failed = 1; f->oom = oom; f->memory = link_memory;
    d3d_retry_failed(&f->retry);
    f->attempts = f->retry.failures;
    char log[2048] = "", vlog[1024] = "", plog[1024] = "";
    GLint vok = 0, pok = 0;
    if (p->gl) glGetProgramInfoLog(p->gl, sizeof log, NULL, log);
    if (p->vs_gl) { glGetShaderiv(p->vs_gl, GL_COMPILE_STATUS, &vok); glGetShaderInfoLog(p->vs_gl, sizeof vlog, NULL, vlog); }
    if (p->ps_gl) { glGetShaderiv(p->ps_gl, GL_COMPILE_STATUS, &pok); glGetShaderInfoLog(p->ps_gl, sizeof plog, NULL, plog); }
    void_log("[d3d9] program failed key=%016llx%016llx vs=%016llx ps=%016llx mask=%x ff=%u alpha=%d srgb=%x frame=%u attempt=%u/%u at_ns=%llu oom=%d before=%04X after=%04X vs_ok=%d ps_ok=%d elapsed=%.3f ms; draw skipped; link=%s; vs_log=%s; ps_log=%s",
        (unsigned long long)key[0], (unsigned long long)key[1], (unsigned long long)(vs ? vs->code_key : 0),
        (unsigned long long)(ps ? ps->code_key : 0), bgra_mask, ff_id, alpha_mode, srgb_key,
        d3d_rt_device() ? d3d_rt_device()->frame : 0, f->attempts, PROGRAM_LINK_ATTEMPTS, (unsigned long long)f->retry.at, oom, before, after, vok, pok,
        (void_perf_now_ns() - began) / 1e6, log, vlog, plog);
    /* Every failure, including a compile failure or a driver log, can recover. */
    uint64_t log_start = void_perf_now_ns();
    if (!f->shown) {
        f->shown = 1;
        GLint vu=0, pu=0, vo=0, pi=0, vt=0, pt=0;
        glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS,&vu); glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS,&pu);
        glGetIntegerv(GL_MAX_VERTEX_OUTPUT_COMPONENTS,&vo); glGetIntegerv(GL_MAX_FRAGMENT_INPUT_COMPONENTS,&pi);
        glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS,&vt); glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&pt);
        void_log("[d3d9] failed program limits uniforms=%d/%d varying-components=%d/%d samplers=%d/%d",vu,pu,vo,pi,vt,pt);
        link_source("vs", vs_final); link_source("ps", ps_final);
    }
    void_log("[d3d9] program failure costs text=%.3f compile=%.3f link=%.3f source-log=%.3f ms retryable=%d",
        (looked - began)/1e6, (compile_done - looked)/1e6, linked ? (linked - compile_done)/1e6 : 0.0,
        (void_perf_now_ns() - log_start)/1e6, 1);
    if (p->gl) { glDeleteProgram(p->gl); p->gl = 0; }
    if (p->owns_vs && p->vs_gl) glDeleteShader(p->vs_gl);
    if (p->owns_ps && p->ps_gl) glDeleteShader(p->ps_gl);
    p->vs_gl = p->ps_gl = 0; p->owns_vs = p->owns_ps = 0;
    if (vs && ps && alpha_mode != 9 && f->retry.failures >= PROGRAM_LINK_ATTEMPTS) {
        const char *renderer = (const char *)glGetString(GL_RENDERER);
        if (renderer && strstr(renderer, "Mali-T")) {
            program_t *fallback = link_program(vs, ps, bgra_mask, ff_gl, ff_id, ff_samplers,
                9, srgb_key | (1u << 22));
            if (fallback && fallback->gl) {
                void_log("[d3d9] program recovered with flat general alpha key=%016llx%016llx frame=%u srgb=%x",
                    (unsigned long long)key[0], (unsigned long long)key[1],
                    d3d_rt_device() ? d3d_rt_device()->frame : 0, srgb_key);
                fallback->alpha_mode = alpha_mode; fallback->srgb_key = srgb_key;
                destroy_program(p); free(vs_text); free(ps_fixed); free(ff_text);
                return fallback;
            }
            if (fallback) destroy_program(fallback);
        }
    }
blocked:
    free(vs_text); free(ps_fixed); free(ff_text);
    return p;

}

static void pack(const umap_t *map, int count, const float (*f)[4], const int32_t (*iv)[4], const int32_t *b,
    float *of, int32_t *oi, int32_t *ob)
{
    for (int k = 0; k < count; ++k) {
        const umap_t *m = &map[k];
        if (m->type == MOJOSHADER_UNIFORM_FLOAT) { memcpy(of, f[m->index], 16u * (uint32_t)m->count); of += 4 * m->count; }
        else if (m->type == MOJOSHADER_UNIFORM_INT) { memcpy(oi, iv[m->index], 16u * (uint32_t)m->count); oi += 4 * m->count; }
        else { for (int i = 0; i < m->count; ++i) ob[i] = b[m->index + i] != 0; ob += m->count; }
    }
}

/* gl-lean: the float registers of a program compared and copied in place, without a packed copy of all of them.
 * Returns whether any of `held` changed, and the range from the first to the last changed vec4. */
static int pack_changed(const umap_t *map, int count, const float (*f)[4], float *held, int *first, int *last)
{
    int at = 0, lo = -1, hi = -1;
    for (int k = 0; k < count; ++k) {
        const umap_t *m = &map[k];
        if (m->type != MOJOSHADER_UNIFORM_FLOAT) continue;
        const float (*from)[4] = f + m->index;
        float *to = held + 4 * at;
        for (int i = 0; i < m->count; ++i) {
            uint64_t a[2], b[2];
            memcpy(a, from[i], 16);
            memcpy(b, to + 4 * i, 16);
            if (!((a[0] ^ b[0]) | (a[1] ^ b[1]))) continue;
            memcpy(to + 4 * i, a, 16);
            if (lo < 0) lo = at + i;
            hi = at + i;
        }
        at += m->count;
    }
    *first = lo; *last = hi;
    return lo >= 0;
}

/* Uploads the vec4 range of `fresh` that differs from what the program holds
 * (`held`, updated): a draw usually changes a matrix or two of the hundreds
 * of constants its program declares. A range that starts past element 0 goes
 * to that element's own location (GLSL ES does not promise consecutive ones);
 * when the compiler dropped that element, the whole array goes from the base. */
static void send_vec4(GLuint prog, const char *name, GLint base, GLint *locs, const float *held, int first, int last);
static void upload_vec4(GLuint prog, const char *name, GLint base, GLint *locs, float *held, const float *fresh,
    int count)
{
    int first = 0, last = count - 1;
    while (first < count && !memcmp(held + 4 * first, fresh + 4 * first, 16)) ++first;
    if (first == count) return;
    while (last > first && !memcmp(held + 4 * last, fresh + 4 * last, 16)) --last;
    memcpy(held + 4 * first, fresh + 4 * first, 16u * (uint32_t)(last - first + 1));
    send_vec4(prog, name, base, locs, held, first, last);
}

static void send_vec4(GLuint prog, const char *name, GLint base, GLint *locs, const float *held, int first, int last)
{
    if (first && locs[first] == -2) {
        char element[64];
        snprintf(element, sizeof element, "%s[%d]", name, first);
        locs[first] = glGetUniformLocation(prog, element);
    }
    if (!first) glUniform4fv(base, last + 1, held);
    else if (locs[first] >= 0) glUniform4fv(locs[first], last - first + 1, held + 4 * first);
    else glUniform4fv(base, last + 1, held);
}

static void upload_ints(GLint loc, int32_t *held, const int32_t *fresh, int count, int vec4)
{
    size_t bytes = (size_t)count * (vec4 ? 16u : 4u);
    if (!memcmp(held, fresh, bytes)) return;
    memcpy(held, fresh, bytes);
    if (vec4) glUniform4iv(loc, count, held);
    else glUniform1iv(loc, count, held);
}

void d3d_shader_upload(d3d_device *dev, float half_x, float half_y, int alpha_func, float alpha_ref)
{
    program_t *p = current_program;
    if (!p) return;
    if (p->uploaded_generation != d3d_constant_generation) {
        /* D3D9 limits: 256 vertex and 224 pixel float registers, 16 int and 16 bool each. */
        static float vs_f[256 * 4 + 4], ps_f[256 * 4 + 4];
        static int32_t vs_i[16 * 4 + 4], ps_i[16 * 4 + 4], vs_b[16 + 1], ps_b[16 + 1];
        if (p->vs_f_count > 256 || p->ps_f_count > 256 || p->vs_i_count > 16 || p->ps_i_count > 16 ||
            p->vs_b_count > 16 || p->ps_b_count > 16)
            void_fatal("shader constants beyond the D3D9 register files (%d/%d/%d, %d/%d/%d)",
                p->vs_f_count, p->vs_i_count, p->vs_b_count, p->ps_f_count, p->ps_i_count, p->ps_b_count);
        if (gl_lean) {
            int first, last;
            if (p->loc_vs_f >= 0 && p->vs_f_count &&
                pack_changed(p->vs_map, p->vs_map_count, (const float (*)[4])dev->st.vs_f, p->vs_f, &first, &last))
                send_vec4(p->gl, "vs_uniforms_vec4", p->loc_vs_f, p->vs_f_loc, p->vs_f, first, last);
            if (p->loc_ps_f >= 0 && p->ps_f_count &&
                pack_changed(p->ps_map, p->ps_map_count, (const float (*)[4])dev->st.ps_f, p->ps_f, &first, &last))
                send_vec4(p->gl, "ps_uniforms_vec4", p->loc_ps_f, p->ps_f_loc, p->ps_f, first, last);
            if (!(p->vs_i_count | p->vs_b_count | p->ps_i_count | p->ps_b_count)) goto constants_held;
        }
        /* D3DX has already evaluated effect preshaders and uploaded their outputs. */
        pack(p->vs_map, p->vs_map_count, (const float (*)[4])dev->st.vs_f, (const int32_t (*)[4])dev->st.vs_i, dev->st.vs_b, vs_f, vs_i, vs_b);
        pack(p->ps_map, p->ps_map_count, (const float (*)[4])dev->st.ps_f, (const int32_t (*)[4])dev->st.ps_i, dev->st.ps_b, ps_f, ps_i, ps_b);
        if (!gl_lean && p->loc_vs_f >= 0 && p->vs_f_count)
            upload_vec4(p->gl, "vs_uniforms_vec4", p->loc_vs_f, p->vs_f_loc, p->vs_f, vs_f, p->vs_f_count);
        if (p->loc_vs_i >= 0 && p->vs_i_count) upload_ints(p->loc_vs_i, p->vs_i, vs_i, p->vs_i_count, 1);
        if (p->loc_vs_b >= 0 && p->vs_b_count) upload_ints(p->loc_vs_b, p->vs_b, vs_b, p->vs_b_count, 0);
        if (!gl_lean && p->loc_ps_f >= 0 && p->ps_f_count)
            upload_vec4(p->gl, "ps_uniforms_vec4", p->loc_ps_f, p->ps_f_loc, p->ps_f, ps_f, p->ps_f_count);
        if (p->loc_ps_i >= 0 && p->ps_i_count) upload_ints(p->loc_ps_i, p->ps_i, ps_i, p->ps_i_count, 1);
        if (p->loc_ps_b >= 0 && p->ps_b_count) upload_ints(p->loc_ps_b, p->ps_b, ps_b, p->ps_b_count, 0);
constants_held:
        p->uploaded_generation = d3d_constant_generation;
    }
    if (p->loc_vpos >= 0) {
        /* GLES fragment coordinates use the lower-left origin; SM3 VPOS uses
         * the upper-left origin. Vulkan handles this in its offline source. */
        d3d_surface *target = d3d_gl_ui_target(dev, dev->rt[0]);
        float height = target ? (float)target->height : (float)dev->st.viewport[3];
        if (!gl_lean || p->last_vpos != height) {
            glUniform2f(p->loc_vpos, -1.0f, height);
            p->last_vpos = height;
        }
    }
    if (p->loc_half >= 0 && (p->last_half[0] != half_x || p->last_half[1] != half_y)) {
        glUniform2f(p->loc_half, half_x, half_y);
        p->last_half[0] = half_x; p->last_half[1] = half_y;
    }
    /* Horizon tilt: a by-name location lookup and an upload at every draw were
     * the driver's busiest work on the render thread; the program keeps its
     * value, so only a changed angle goes. */
    if (p->loc_roll >= 0) {
        extern uint32_t void_input_horizon_bits(void);
        uint32_t bits = void_input_horizon_bits();
        if (bits != p->roll_bits) {
            extern void void_input_horizon(float *, float *);
            float cosine, sine;
            void_input_horizon(&cosine, &sine);
            glUniform2f(p->loc_roll, cosine, sine);
            p->roll_bits = bits;
        }
    }
    if (p->loc_alpha_func >= 0 && p->last_alpha_func != alpha_func) {
        glUniform1i(p->loc_alpha_func, alpha_func);
        p->last_alpha_func = alpha_func;
    }
    if (p->loc_alpha_ref >= 0 && p->last_alpha_ref != alpha_ref) {
        glUniform1f(p->loc_alpha_ref, alpha_ref);
        p->last_alpha_ref = alpha_ref;
    }
}

/* Bind the program for (vs, ps, D3DCOLOR inputs). bgra_of(usage, index) says
 * whether that input is fed by a D3DCOLOR element. */
int d3d_shader_bind2(d3d_device *dev, d3d_shader *vs, d3d_shader *ps, int (*bgra_of)(d3d_device *, int, int),
    int *attr_count, const int **attr_usage, const int **attr_index, uint32_t *ps_samplers, uint32_t *vs_samplers,
    const int **ps_types, const int **vs_types)
{
    pending_link_failure = NULL;
    if ((vs && !shader_type_ok(vs, 0)) || (ps && !shader_type_ok(ps, 1)) || (!vs && !ps)) return 0;
    if (vs && !vs->same) run_shader_created(&vs);   /* drawn before its record came (d3d_wrap_shader) */
    if (ps && !ps->same) run_shader_created(&ps);
    if (vs) vs = vs->same;
    if (ps) ps = ps->same;
    uint32_t mask = 0, ff_id = 0, ff_samplers = 0;
    GLuint ff_gl = 0;
    if (vs && mask_valid && mask_vs == vs && mask_decl == dev->st.decl) {
        mask = cached_mask;
    } else if (vs && dev->st.decl && vs->decl_epoch == decl_epoch && (vs->decl_seen[0] == dev->st.decl || vs->decl_seen[1] == dev->st.decl)) {
        mask = vs->decl_mask[vs->decl_seen[0] != dev->st.decl];
        mask_vs = vs; mask_decl = dev->st.decl; cached_mask = mask; mask_valid = 1;
    } else if (vs) {
        if (vs->lib) {
            int n = vs->lib->nattr < 16 ? (int)vs->lib->nattr : 16;
            for (int i = 0; i < n; ++i)
                if (bgra_of(dev, vs->lib->attr[i].usage, vs->lib->attr[i].index)) mask |= 1u << i;
        } else {
            for (int i = 0; i < vs->parse->attribute_count && i < 16; ++i)
                if (bgra_of(dev, vs->parse->attributes[i].usage, vs->parse->attributes[i].index)) mask |= 1u << i;
        }
        mask_vs = vs; mask_decl = dev->st.decl; cached_mask = mask; mask_valid = 1;
        if (vs->decl_epoch != decl_epoch) { vs->decl_seen[0] = vs->decl_seen[1] = NULL; vs->decl_epoch = decl_epoch; }
        if (dev->st.decl) {
            vs->decl_seen[1] = vs->decl_seen[0]; vs->decl_mask[1] = vs->decl_mask[0];
            vs->decl_seen[0] = dev->st.decl; vs->decl_mask[0] = mask;
        }
    }
    /* A missing shader is replaced by the fixed-function half for the current state. */
    if (!vs) ff_gl = d3d_ff_vertex_stage(dev, ps->source, &ff_id);
    else if (!ps) ff_gl = d3d_ff_pixel_stage(dev, vs->source, &ff_id, &ff_samplers);
    if ((!vs || !ps) && !ff_gl) return 0;
    int alpha_mode = ps ? alpha_test_mode(dev->st.rs) : 9;
    uint32_t srgb_key = d3d_gl_srgb_key(dev);
    if (!vs || !ps) srgb_key &= ~(1u << 29);   /* gles-fade knows the game's own pairs only */
    program_t *p = current_program;
    /* Consecutive draws with the same complete key need no hash/chain walk. */
    if (!p || !program_is(p, vs, ps, mask, ff_id, alpha_mode, srgb_key)) {
        program_t **slot = program_slot(vs, ps, mask, ff_id, alpha_mode, srgb_key);
        p = *slot;
        while (p && !program_is(p, vs, ps, mask, ff_id, alpha_mode, srgb_key)) p = p->next;
        if (p && !p->gl) {
            if (!link_failure_retry(p->failure)) return 0;
            program_t **remove = slot;
            while (*remove != p) remove = &(*remove)->next;
            *remove = p->next; destroy_program(p); p = NULL;
        }
        if (!p) {
            p = link_program(vs, ps, mask, ff_gl, ff_id, ff_samplers, alpha_mode, srgb_key);
            if (!p) return 0;
            p->next = *slot;
            *slot = p;
        }
    }
    if (!p->gl) {
        if (p->failure) pending_link_failure = p->failure;
        return 0;
    }
    if (current_program != p) glUseProgram(p->gl);
    current_program = p;
    if (p->loc_boa_strength >= 0) glUniform1f(p->loc_boa_strength, ss_boa_get(BOA_SHARPEN) / 100.0f);
    if (!p->drawn) p->drawn = d3d_program_fresh = 1;
    for (uint32_t left = p->lod_mask; left; left &= left - 1u) {
        unsigned i = (unsigned)__builtin_ctz(left);
        d3d_texture *t = dev->st.textures[i];
        float skip = t ? (float)TEX_RT(t)->rt_mip_skip : 0.0f;
        if (p->lod_skip_value[i] != skip) {
            glUniform1f(p->lod_skip_loc[i], skip);
            p->lod_skip_value[i] = skip;
        }
    }
    if (!vs || !ps) d3d_ff_uniforms(dev, p->gl, !vs, !ps);
    *attr_count = p->attr_count;
    *attr_usage = p->attr_usage;
    *attr_index = p->attr_index;
    *ps_samplers = p->ps_sampler_mask;
    *vs_samplers = p->vs_sampler_mask;
    *ps_types = p->ps_sampler_type;
    *vs_types = p->vs_sampler_type;
    return 1;
}

int d3d_shader_bind(d3d_device *dev, d3d_shader *vs, d3d_shader *ps, uint32_t *attribute_mask,
    int *attribute_usage, int *attribute_index, int *attribute_count, int *needs_bgra)
{
    (void)dev; (void)vs; (void)ps; (void)attribute_mask; (void)attribute_usage; (void)attribute_index;
    (void)attribute_count; (void)needs_bgra;
    return 0;
}

void d3d_shader_forget_current(void) { current_program = NULL; mask_valid = 0; }

void d3d_shader_failed_draw(uint32_t primitive, unsigned indexed, unsigned vertices)
{
    link_failure *f = pending_link_failure;
    if (!f || f->draw_shown) return;
    f->draw_shown = 1;
    void_log("[d3d9] skipped draw key=%016llx%016llx primitive=%u indexed=%u vertices=%u",
        (unsigned long long)f->key[0], (unsigned long long)f->key[1], primitive, indexed, vertices);
}

int d3d_shader_failure_exhausted(void)
{
    return pending_link_failure && pending_link_failure->retry.failures >= PROGRAM_LINK_ATTEMPTS;
}

/* A program of the port itself (d3d9_glpost.inc) through the same cache; 0 = it cannot be made. */
GLuint d3d_port_program(const char *name, const char *vs, const char *ps)
{
    static const program_t none;
    uint64_t key[2], start = void_perf_now_ns();
    GLuint gl = 0;
    GLint ok = 0;
    int cache = binary_usable();
    program_key(vs, ps, &none, key);
    link_failure *failure = link_failure_get(key);
    if (!link_failure_retry(failure)) return 0;
    GLenum before = link_errors("before port program");
    if (cache) gl = binary_load(key);
    if (gl) { failure->failed = failure->attempts = 0; d3d_retry_success(&failure->retry); return gl; }
    ++failure->attempts;
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, ps);
    if (v && f) {
        gl = glCreateProgram();
        glAttachShader(gl, v);
        glAttachShader(gl, f);
        if (cache) glProgramParameteri(gl, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
        glLinkProgram(gl);
        glGetProgramiv(gl, GL_LINK_STATUS, &ok);
        if (!ok) {
            char text[400] = "";
            glGetProgramInfoLog(gl, sizeof text, NULL, text);
            void_log("[d3d9] port program %s: %s", name, text);
            glDeleteProgram(gl);
            gl = 0;
        } else if (cache) binary_store(gl, key);
    }
    GLenum after = link_errors("after port program");
    failure->failed = !gl;
    if (!gl) {
        failure->oom = before == GL_OUT_OF_MEMORY || after == GL_OUT_OF_MEMORY;
        failure->memory = link_memory;
        d3d_retry_failed(&failure->retry);
        failure->attempts = failure->retry.failures;
        if (!failure->shown) { failure->shown = 1; link_source("port-vs", vs); link_source("port-ps", ps); }
        void_log("[d3d9] port program %s unavailable attempt=%u/%u at_ns=%llu before=%04X after=%04X; effect skipped",
            name, failure->attempts, PROGRAM_LINK_ATTEMPTS, (unsigned long long)failure->retry.at, before, after);
    }
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    if (gl) { failure->attempts = 0; d3d_retry_success(&failure->retry); }
    if (gl) void_log("[d3d9] port program %s built in %.1f ms", name, (double)(void_perf_now_ns() - start) / 1e6);
    return gl;
}

#include "d3d9_progpack.inc"

/* Called in queue order before a declaration allocation can be reused. */
void d3d_shader_forget_decl(const void *decl)
{
    if (mask_decl == decl) mask_valid = 0;
    ++decl_epoch;
}

/* The registers whose values the current program holds, the vertex ones first; -1: too many, not only floats, or its vertex
 * shader reads textures. */
int d3d_shader_constants_read(uint16_t *reg, int room, int *vertex)
{
    const program_t *p = current_program;
    int n = 0;
    if (!p || p->vs_sampler_mask) return -1;
    for (int part = 0; part < 2; ++part) {
        const umap_t *map = part ? p->ps_map : p->vs_map;
        for (int k = 0, count = part ? p->ps_map_count : p->vs_map_count; k < count; ++k) {
            if (map[k].type != MOJOSHADER_UNIFORM_FLOAT || n + map[k].count > room) return -1;
            for (int i = 0; i < map[k].count; ++i) reg[n++] = (uint16_t)(map[k].index + i);
        }
        if (!part) *vertex = n;
    }
    return n;
}

/* Frame tracing (d3d9_gl.c): the current program's vertex GLSL, once per
 * program, and the packed vertex constants it was given. */
void d3d_shader_trace(void)
{
    program_t *p = current_program;
    if (!p) return;
    d3d_device *dev = d3d_rt_device();
    for (unsigned slot = 0; dev && slot < 16; ++slot) if (p->ps_sampler_mask & (1u << slot)) {
        d3d_texture *t = (d3d_texture *)dev->st.textures[slot];
        const uint32_t *ss = dev->st.ss[slot];
        void_log("[trace]   sampler p%u texture=%u target=%X format=%u depth=%u levels=%u lod=%u mag=%u min=%u mip=%u maxMip=%u bias=%08X addr=%u/%u/%u border=%08X",
            slot, t ? t->gl : 0, t ? t->target : 0, t && t->fmt ? t->fmt->d3d : 0,
            t && t->fmt ? t->fmt->depth : 0, t ? t->levels : 0, t ? t->lod : 0,
            ss[5], ss[6], ss[7], ss[9], ss[8], ss[1], ss[2], ss[3], ss[4]);
    }
    static program_t *shown[256];
    static int shown_count;
    int seen = 0;
    for (int i = 0; i < shown_count; ++i) if (shown[i] == p) seen = 1;
    if (!seen && shown_count < 256) {
        shown[shown_count++] = p;
        for (int pixel = 0; pixel < 2; ++pixel) {
            d3d_shader *shader = pixel ? p->ps : p->vs;
            if (!shader) continue;
            char path[1100];
            snprintf(path, sizeof path, "%s/trace-program-%u.%s", void_data_dir(), p->gl, pixel ? "frag" : "vert");
            FILE *file = fopen(path, "w");
            if (file) { fputs(shader->source, file); fclose(file); }

        }
        void_log("[trace]   program %u injected alpha mode %d", p->gl, p->alpha_mode);
        if (p->vs) void_log("[trace]   vertex GLSL of program %u:\n%s", p->gl, p->vs->source);
        if (p->ps) void_log("[trace]   pixel GLSL of program %u:\n%s", p->gl, p->ps->source);
    }
    char line[2048];
    size_t n = 0;
    line[0] = 0;
    for (int i = 0; i < p->vs_map_count && n < sizeof line - 64; ++i)
        n += (size_t)snprintf(line + n, sizeof line - n, " c%d x%d", p->vs_map[i].index, p->vs_map[i].count);
    void_log("[trace]   vs uniform map:%s", line);
    n = 0;
    line[0] = 0;
    for (int i = 0; i < p->vs_f_count && i < 32 && n < sizeof line - 96; ++i)
        n += (size_t)snprintf(line + n, sizeof line - n, " [%d](%.9g %.9g %.9g %.9g)", i, p->vs_f[4 * i], p->vs_f[4 * i + 1],
            p->vs_f[4 * i + 2], p->vs_f[4 * i + 3]);
    void_log("[trace]   vs uniforms:%s", line);
    n = 0;
    line[0] = 0;
    for (int i = 0; i < p->ps_map_count && n < sizeof line - 64; ++i)
        n += (size_t)snprintf(line + n, sizeof line - n, " c%d x%d", p->ps_map[i].index, p->ps_map[i].count);
    void_log("[trace]   ps uniform map:%s", line);
    n = 0;
    line[0] = 0;
    for (int i = 0; i < p->ps_f_count && i < 16 && n < sizeof line - 96; ++i)
        n += (size_t)snprintf(line + n, sizeof line - n, " [%d](%.9g %.9g %.9g %.9g)", i, p->ps_f[4 * i], p->ps_f[4 * i + 1],
            p->ps_f[4 * i + 2], p->ps_f[4 * i + 3]);
    void_log("[trace]   ps uniforms:%s", line);
}
