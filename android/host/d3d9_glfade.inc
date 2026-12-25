/* Option gles-fade: the screen-door fade of the G-buffer shaders is left out of draws that it can not cut. Included by the
 * unit that includes d3d9_srgb.inc.
 *
 * Nearly every material ends its vertex shader with (range = c45.x, start = c44.x, w = distance to the camera plane)
 *     fade = (range >= 0 ? 2 : 0) + clamp(1 - (w - start) / range, 0, 2)
 * and begins its pixel shader with
 *     if (fade < 8x8 pattern[pixel].a) discard;
 * A pattern texel is at most 1, so with range >= 0 no pixel is ever discarded. But a shader that may discard keeps a tiling
 * GPU from writing the depth before shading: hidden pixels are shaded in full. The variant without the discard draws the
 * same pixels, and the compiler drops the pattern's coordinates and its texture read with it.
 *
 * The shaders are recognised by their text, statement by statement; anything else keeps the game's shader. */
typedef struct { const char *at; int n; size_t from; } fade_line;     /* one line, its length and its place in the text */

/* The lines of main(), without their indentation. `*l` and `*copy` are to be freed; 0 lines: nothing to look at. */
static int fade_lines(const char *text, fade_line **l, char **copy)
{
    enum { ROOM = 2048 };
    const char *body = strstr(text, "void port_srgb_main(");      /* a text of the pack is a finished variant */
    if (!body) body = strstr(text, "void main(");
    int n = 0;
    *l = body ? (fade_line *)malloc(ROOM * sizeof **l) : NULL;
    *copy = body ? strdup(body) : NULL;
    if (!*l || !*copy) return 0;
    for (char *p = *copy; *p;) {
        p += strspn(p, " \t\r\n");
        size_t length = strcspn(p, "\r\n");
        if (!length) break;
        if (n == ROOM) return 0;
        (*l)[n].at = p;
        (*l)[n].from = (size_t)(body - text) + (size_t)(p - *copy);
        (*l)[n++].n = (int)length;
        p += length;
        if (*p) *p++ = 0;
    }
    return n;
}

/* The line is exactly what the format gives, with %n at its end stored in `end`. */
#define FADE_LINE(l, end, want, ...) (end = -1, sscanf((l).at, __VA_ARGS__, &end) == (want) && end == (l).n)

static int fade_channel(char c) { return c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : c == 'w' ? 3 : -1; }

/* The last line before `i` that writes component c of vs_r<reg>, or -1. */
static int fade_written(const fade_line *l, int i, int reg, char c)
{
    while (--i >= 0) {
        int r = -1, end = 0;
        char mask[8] = "";
        if (strncmp(l[i].at, "vs_r", 4)) continue;
        if (sscanf(l[i].at, "vs_r%d.%4[xyzw] =%n", &r, mask, &end) == 2 && end ? r == reg && strchr(mask, c)
                : (end = 0, sscanf(l[i].at, "vs_r%d =%n", &r, &end) == 1 && end && r == reg)) return i;
    }
    return -1;
}

/* Component c of the vertex shader's literal vs_c<reg>. */
static int fade_literal(const char *text, int reg, char c, float *value)
{
    char name[40];
    float v[4];
    snprintf(name, sizeof name, "const vec4 vs_c%d = vec4(", reg);
    const char *at = strstr(text, name);
    if (!at || fade_channel(c) < 0 || sscanf(at + strlen(name), "%f, %f, %f, %f)", v, v + 1, v + 2, v + 3) != 4) return 0;
    *value = v[fade_channel(c)];
    return 1;
}

static int fade_is(const char *text, int reg, char c, float want)
{
    float v;
    return fade_literal(text, reg, c, &v) && v == want;
}

/* The number of the interpolator behind a shader's own name for it, "#define vs_o3 io_5_2" -> 2. */
static int fade_interpolator(const char *text, const char *name)
{
    char line[40];
    int io, usage;
    snprintf(line, sizeof line, "#define %s io_", name);
    const char *at = strstr(text, line);
    return at && sscanf(at + strlen(line), "%d_%d", &usage, &io) == 2 && usage == 5 && io >= 0 && io < 16 ? io : -1;
}

/* Vertex shader: bit 4 * interpolator + component is set when that output is at least 2 whenever c45.x >= 0. */
static uint64_t fade_outputs(const char *text)
{
    uint64_t found = 0;
    fade_line *l;
    char *copy;
    if (!strstr(text, "#define vs_c45 vs_uniforms_vec4[")) return 0;
    int n = fade_lines(text, &l, &copy);
    for (int i = 0; i < n; ++i)            /* straight code only */
        if (!strncmp(l[i].at, "if", 2) || !strncmp(l[i].at, "for", 3) || !strncmp(l[i].at, "else", 4)) n = 0;
    for (int i = 0; i < n; ++i) {
        int out, a, two, b, r, z, lit, end, k, writes = 0;
        char oc, ac, twoc, bc, zc, mask[8], from[8], name[16];
        if (!FADE_LINE(l[i], end, 8, "vs_o%d.%c = (vs_r%d.%c * vs_c%d.%c) + vs_r%d.%c;%n", &out, &oc, &a, &ac, &two, &twoc, &b, &bc)) continue;
        if (fade_channel(oc) < 0 || !fade_is(text, two, twoc, 2.0f)) continue;
        for (k = 0; k < n; ++k) {          /* no other line writes the output */
            if (sscanf(l[k].at, "vs_o%d", &r) != 1 || r != out) continue;
            mask[0] = 0;
            writes += sscanf(l[k].at, "vs_o%d.%4[xyzw]", &r, mask) != 2 || strchr(mask, oc) != NULL;
        }
        if (writes != 1) continue;
        /* a = c45.x >= 0 */
        k = fade_written(l, i, a, ac);
        if (k < 0 || !FADE_LINE(l[k], end, 4, "vs_r%d.%c = float(vs_c45.x >= vs_r%d.%c);%n", &r, &from[0], &z, &zc) || from[0] != ac) continue;
        k = fade_written(l, k, z, zc);
        if (k < 0) continue;
        if (FADE_LINE(l[k], end, 4, "vs_r%d.%4[xyzw] = vs_c%d.%4[xyzw];%n", &r, mask, &lit, from)) {
            if (strlen(mask) != strlen(from) || !fade_is(text, lit, from[strchr(mask, zc) - mask], 0.0f)) continue;
        } else if (!FADE_LINE(l[k], end, 2, "vs_r%d = vs_c%d;%n", &r, &lit) || !fade_is(text, lit, zc, 0.0f)) continue;
        /* b = min(max(.., 0), 2) */
        int rb;
        char c1, c2;
        k = fade_written(l, i, b, bc);
        if (k < 0 || !FADE_LINE(l[k], end, 6, "vs_r%d.%c = min(vs_r%d.%c, vs_c%d.%c);%n", &r, &c1, &rb, &c2, &lit, &zc) || c1 != bc || rb != b || c2 != bc ||
            !fade_is(text, lit, zc, 2.0f)) continue;
        k = fade_written(l, k, b, bc);
        if (k < 0 || !FADE_LINE(l[k], end, 6, "vs_r%d.%c = max(vs_r%d.%c, vs_c%d.%c);%n", &r, &c1, &rb, &c2, &lit, &zc) || c1 != bc || rb != b || c2 != bc ||
            !fade_is(text, lit, zc, 0.0f)) continue;
        snprintf(name, sizeof name, "vs_o%d", out);
        k = fade_interpolator(text, name);
        if (k >= 0) found |= UINT64_C(1) << (4 * k + fade_channel(oc));
    }
    free(l);
    free(copy);
    return found;
}

/* Pixel shader: the discard of the fade, NULL when there is not exactly one. `input`: 4 * interpolator + component. */
static const char *fade_discard(const char *text, int *input, int *length)
{
    const char *at = NULL;
    fade_line *l;
    char *copy;
    int n = fade_lines(text, &l, &copy), found = 0;
    for (int i = 2; i < n; ++i) {
        int r, a, b, c, v, end;
        char k[5], name[16];
        if (!FADE_LINE(l[i], end, 1, "if (any(lessThan(ps_r%d.xyz, vec3(0.0)))) discard;%n", &r)) continue;
        if (!FADE_LINE(l[i - 1], end, 4, "ps_r%d = -ps_r%d.wwww + ps_v%d.%4[xyzw];%n", &a, &b, &v, k) || a != r || b != r) continue;
        if (!FADE_LINE(l[i - 2], end, 2, "ps_r%d = texture2D(ps_s10, ps_r%d.xy);%n", &a, &c) || a != r) continue;
        if (strlen(k) != 4 || k[1] != k[0] || k[2] != k[0] || k[3] != k[0]) continue;
        snprintf(name, sizeof name, "ps_v%d", v);
        int io = fade_interpolator(text, name);
        if (io < 0) continue;
        *input = 4 * io + fade_channel(k[0]);
        *length = l[i].n;
        at = text + l[i].from;
        ++found;
    }
    free(l);
    free(copy);
    return found == 1 ? at : NULL;
}

/* With c45.x >= 0 the discard of this pair's fade never happens (the pack asks with the texts of a record). */
int d3d_gl_fade_pair(const char *vs, const char *ps)
{
    int input, length;
    return fade_discard(ps, &input, &length) && fade_outputs(vs) >> input & 1u;
}

/* The same for shader objects, looked up once per shader. */
int d3d_gl_fade_shaders(d3d_shader *vs, d3d_shader *ps)
{
    if (!ps->fade_known) {
        int input, length;
        ps->fade_known = 1;
        ps->fade = ps->source && fade_discard(ps->source, &input, &length) ? (uint64_t)input + 1u : 0;
    }
    if (!ps->fade) return 0;
    if (!vs->fade_known) {
        vs->fade_known = 1;
        vs->fade = vs->source ? fade_outputs(vs->source) : 0;
    }
    return (int)(vs->fade >> (ps->fade - 1u) & 1u);
}

/* The pixel shader without that discard, malloc'd. */
static char *fade_source(const char *source)
{
    int input, length;
    const char *at = fade_discard(source, &input, &length);
    char *text = strdup(source);
    if (!text) void_fatal("Cannot allocate GLES fade variant");
    if (at) memset(text + (at - source), ' ', (size_t)length);
    return text;
}
