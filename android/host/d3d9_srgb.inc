/* GLES-only, compile-time variants for DX9-class sRGB conversion. All helpers
 * use highp explicitly; neither conversion ever changes the sampled alpha. */
#include "d3d9_glfade.inc"
#include "d3d9_glblur.inc"
#include "d3d9_boa.inc"

/* Key bits 20, 21, 23: debanding, FXAA and sharpening in the existing picture passes. */
/* Key bit 26: the lighting shader without shadow look-ups where the sun gives no light (option gles-light-sun, d3d9_gllight.inc).
 * Key bit 27: the motion blur finds its matrix by number (option gles-blur, d3d9_glblur.inc).
 * Key bit 29: without the discard of the fade (option gles-fade, d3d9_glfade.inc).
 * Key bits 24, 25: a reader of the attached depth buffer reads the G-buffer's (option gles-light-swap, depth_left_source).
 * Key bit 28: the lighting shader without its depth write (option gles-light-early, d3d9_gllight.inc).
 * Key bit 30: s3 holds, for every pixel, the texel that this pixel asks for (option gles-light, d3d9_gllight.inc). */
/* Key bit 26. All twelve lighting shaders with a shadow map (light_sun_shaders) hold the same five lines, in registers of their own:
 * the sun's light at this angle, read after the shadow. It is read before the shadow now, and the shadow only where it is not 0.
 * Afterwards the shader multiplies the shadow by this texel's rgb, or by a term with its alpha, and by nothing else. */
static char *sun_source(const char *source)
{
    static const char test[] = "\tif (ps_r2.%c < ps_c40.%c) {\n", light[] =
        "\tps_r2.%c = dot(ps_r1.xyz, ps_c22.xyz);\n\tps_r2.%c = -ps_r2.%c + -ps_c2.w;\n\tps_r%c.x = ps_r2.%c * -ps_c0.z;\n"
        "\tps_r%c.y = -ps_c1.w;\n\tps_r%c = texture2D(ps_s4, ps_r%c.xy);\n";
    static const char before[] = "\thighp vec4 port_sun;\n\tport_sun.w = dot(ps_r1.xyz, ps_c22.xyz);\n\tport_sun.w = -port_sun.w + -ps_c2.w;\n"
        "\tport_sun.x = port_sun.w * -ps_c0.z;\n\tport_sun.y = -ps_c1.w;\n\tport_sun = texture2D(ps_s4, port_sun.xy);\n";
    char *text = malloc(strlen(source) + 512), line[320];
    if (!text) void_fatal("Cannot allocate GLES light variant");
    strcpy(text, "another shader");                  /* does not compile: the caller goes back to the game's shader */
    const char *at = strstr(source, "\tif (ps_r2."), *read = strstr(source, " = texture2D(ps_s4, ps_r");
    if (!at || !read || read < at || read - source < 5) return text;
    snprintf(line, sizeof line, test, at[11], at[22]);
    if (strncmp(at, line, strlen(line))) return text;
    char r = read[-1], c = 0;
    const char *first = NULL;
    for (const char *p = "xyzw"; *p && !first; ++p) {
        snprintf(line, sizeof line, light, *p, *p, *p, r, *p, r, r, r);
        first = strstr(at, line);
        c = *p;
    }
    if (!first || !c) return text;
    size_t length = strlen(line);
    for (const char *p = at; (p = strstr(p, "ps_r1.")) != NULL && p < first; ++p)
        if (p[-1] == '\t') return text;               /* the normal changes in between */
    sprintf(text, "%.*s%s\tif (ps_r2.%c < ps_c40.%c && any(notEqual(port_sun, vec4(0.0)))) {\n%.*s\tps_r%c = port_sun;\n%s", (int)(at - source), source,
        before, at[11], at[22], (int)(first - at - (ptrdiff_t)strlen("\tif (ps_r2.x < ps_c40.x) {\n")), at + strlen("\tif (ps_r2.x < ps_c40.x) {\n"), r, first + length);
    return text;
}

/* Key bits 24, 25: the shader reads the depth buffer through s3, s12 or s13 (1, 2, 3), each texel from the column to the left
 * (option gles-light-swap, moved_sampler in d3d9_glswap.inc). */
static char *depth_left_source(const char *source, uint32_t which)
{
    static const char end[] = ", ivec2(-1, 0))";
    char from[24], to[28];
    unsigned sampler = which == 1 ? 3 : which + 10;
    int length = snprintf(from, sizeof from, "texture2D(ps_s%u,", sampler);
    snprintf(to, sizeof to, "textureOffset(ps_s%u,", sampler);
    size_t reads = 0;
    for (const char *p = source; (p = strstr(p, from)) != NULL; p += length) ++reads;
    char *text = malloc(strlen(source) + reads * (sizeof end + sizeof to) + 32), *w = text;
    if (!text) void_fatal("Cannot allocate GLES depth variant");
    if (!reads) return strcpy(text, "the depth is not read");      /* does not compile: the caller makes a copy */
    for (const char *p = source; *p;) {
        if (strncmp(p, from, (size_t)length)) { *w++ = *p++; continue; }
        w += sprintf(w, "%s", to);
        p += length;
        for (unsigned depth = 1; *p && depth; ++p) {
            depth += *p == '(';
            depth -= *p == ')';
            if (depth) *w++ = *p;
        }
        w += sprintf(w, "%s", end);
    }
    *w = 0;
    return text;
}

/* Recognize the translator's literal declarations. A register macro can evaluate
 * its subscript three times, or hide control flow from the line rewriter. */
static int srgb_flat_decl(const char *line, unsigned *outputs, unsigned *aliases)
{
    static const char *const forms[] = {
        "#version 310 es", "#define texture2D texture", "#define texture2DLod textureLod",
        "#define texture2DProj textureProj", "#define texture2DGrad textureGrad",
        "#define texture2DProjGrad textureProjGrad", "#define texture3D texture",
        "#define texture3DLod textureLod", "#define textureCube texture",
        "#define textureCubeLod textureLod", "#define texture2DRect texture",
        "#define texture2DRectProj textureProj", "#define texture2DRectLod textureLod",
        "#define ps_c@ ps_uniforms_vec4[@]", "#define ps_v@ io_@_@", "#define ps_t@ io_@_@",
        "#define ps_oDepth gl_FragDepth", "#define ps_oC$ _gl_FragData_$",
        "layout(location = $) out highp vec4 _gl_FragData_$;", "layout(location=$) out vec4 _gl_FragData_$;",
        "layout(location=$) out highp vec4 _gl_FragData_$;", "layout(location = $) out vec4 _gl_FragData_$;",
        "layout(location=$) out highp vec4 ps_oC$;", "layout(location = $) out vec4 ps_oC$;",
        "layout(location = $) out highp vec4 ps_oC$;", "layout(location=$) out vec4 ps_oC$;",
        "precision highp float;", "precision highp sampler2D;", "precision highp samplerCube;",
        "precision highp sampler3D;", "precision mediump int;", "vec4 ps_r@;", "highp vec4 ps_r@;",
        "uniform vec4 ps_uniforms_vec4[@];", "uniform vec2 vposFlip;", "uniform int vpAlphaFunc;",
        "uniform float vpAlphaRef;", "uniform sampler2D ps_s@;", "uniform highp sampler2D ps_s@;",
        "uniform samplerCube ps_s@;", "uniform sampler3D ps_s@;", "in highp vec4 io_@_@;",
        "centroid in highp vec4 io_@_@;", "const float FLT_MAX = 1e38;"
    };
    /* @ is a canonical decimal field, $ the same output slot on both sides. */
    for (size_t i = 0; i < sizeof forms / sizeof *forms; ++i) {
        const char *p = line, *f = forms[i];
        char slot = 0;
        for (; *f; ++f) {
            if (*f == '@') {
                size_t n = strspn(p, "0123456789");
                if (!n || n > 3 || (n > 1 && *p == '0')) break;
                p += n;
            } else if (*f == '$') {
                if (*p < '0' || *p > '3' || (slot && *p != slot)) break;
                slot = *p++;
            } else if (*p != *f) break;
            else ++p;
        }
        if (*f || *p) continue;
        if (slot) {
            unsigned bit = 1u << (slot - '0');
            if (*line == '#') {
                if (!(*aliases & bit)) return 0;
                *aliases &= ~bit;
            } else {
                if (*outputs & bit) return 0;
                *outputs |= bit;
                if (strstr(line, "_gl_FragData_")) *aliases |= bit;
            }
        }
        return 1;
    }
    /* Literal vector constants have no identifiers on the right. */
    int at = 0;
    sscanf(line, "const vec4 ps_c%*3[0-9] = vec4(%n", &at);
    if (!at) sscanf(line, "const ivec4 ps_i%*3[0-9] = ivec4(%n", &at);
    return at && !strcmp(line + at + strspn(line + at, "0123456789., -"), ");");
}

/* cdr_shader_patch.c emits either one test or all seven. Do not inline arbitrary
 * helpers into main's scope, even if they have the right name. */
static int srgb_flat_alpha(const char *body)
{
    static const char start[] = "\tfloat a = floor(clamp(ps_oC0.a, 0.0, 1.0) * 255.0 + 0.5);\n\tbool pass = ";
    static const char *const test[] = { "false", "a < vpAlphaRef", "a == vpAlphaRef", "a <= vpAlphaRef",
        "a > vpAlphaRef", "a != vpAlphaRef", "a >= vpAlphaRef" };
    if (strncmp(body, start, sizeof start - 1)) return 0;
    body += sizeof start - 1;
    int general = !strncmp(body, "true;\n", 6);
    if (general) body += 6;
    for (unsigned i = 0; i < 7; ++i) {
        char line[80];
        if (general) snprintf(line, sizeof line, "\t%sif (vpAlphaFunc == %u) pass = %s;\n", i ? "else " : "", i + 1, test[i]);
        else snprintf(line, sizeof line, "%s;\n", test[i]);
        if (!strncmp(body, line, strlen(line))) {
            body += strlen(line);
            if (!general) break;
        } else if (general || i == 6) return 0;
    }
    return !strcmp(body, "\tif (!pass) discard;\n}");
}

/* Only a complete, unmodified sample may be decoded after its assignment.
 * Keep the original lvalue spelling. Reject nested reads and expression destinations. */
static int srgb_flat_assignment(const char *s, uint32_t key, char dest[12])
{
    int output = !strncmp(s, "ps_oC", 5);
    const char *number = s + (output ? 5 : 4);
    size_t digits = strspn(number, "0123456789");
    if (!digits || digits > 3 || (digits > 1 && *number == '0') || atoi(number) >= (output ? 4 : 256)) return -1;
    const char *p = number + digits;
    size_t n = (size_t)(p - s);
    if (*p == '.') {
        ++p;
        size_t mask = strspn(p, "xyzw");
        if (!mask || mask > 4) return -1;
        p += mask;
    }
    if (strncmp(p, " = ", 3)) return -1;
    const char *rhs = p + 3;
    if (!strstr(rhs, "texture") && !strstr(rhs, "ps_s")) {
        for (const char *q = rhs; *q; ++q)
            if (*q == '=' && !strchr("!=<>", q[-1]) && q[1] != '=') return -1;
        return 0;
    }
    char op[24], unit[3];
    int at = 0;
    if (p != s + n || sscanf(rhs, "%23[a-zA-Z0-9](ps_s%2[0-9], %n", op, unit, &at) != 2 || !at ||
        (*unit == '0' && unit[1]) || atoi(unit) >= 16) return -1;
    if (strcmp(op, "texture2D") && strcmp(op, "textureCube") && strcmp(op, "texture3D") &&
        strcmp(op, "texture2DLod") && strcmp(op, "texture2DGrad") && strcmp(op, "texture2DProj")) return -1;
    const char *args = rhs + at;
    if (!strncmp(args, "vec2(", 5)) {
        args += 5;
        if (strcmp(args + strspn(args, "0123456789., "), "));")) return -1;
    } else if (strncmp(args, "ps_", 3) || strstr(args, "ps_s") ||
        strcmp(args + strspn(args, "ps_rvtc0123456789.xyzw, "), ");")) return -1;
    memcpy(dest, s, n); dest[n] = 0;
    return (key >> atoi(unit)) & 1u;
}

/* A failed Midgard pair keeps the general alpha tail, inlined with exact RGB conversion. */
static char *srgb_flat_source(const char *source, uint32_t key)
{
    const uint32_t filter = key & ((1u << 21) | (1u << 23));
    /* The filter moves s10 reads into expressions. Only other samplers can
     * be decoded independently before inserting that pass. */
    if ((key >> 24) || (filter && (key & (1u << 10))) || strstr(source, "boa_")) return NULL;
    if (!strstr(source, "precision highp float;") || strstr(source, "//") || strstr(source, "/*") ||
        strpbrk(source, "\\\r") || strstr(source, "return") || strstr(source, "port_flat") || strstr(source, "port_srgb") || strstr(source, "ff_")) return NULL;
    size_t len = strlen(source);
    if (len > (SIZE_MAX - 4096) / 8) return NULL;
    size_t cap = len * 8 + 4096;
    char *flat = strdup(source), *text = malloc(cap), *w = text;
    if (!flat || !text) { free(flat); free(text); return NULL; }
    const char *alpha = NULL;
    unsigned outputs = 0, aliases = 0;
    int depth = 0, main_seen = 0, called = 0;
    for (char *p = flat, *next; *p; p = next) {
        next = p + strcspn(p, "\n");
        int nl = *next != 0;
        if (nl) *next++ = 0;
        const char *s = p + strspn(p, " \t");
        char dest[12];
        int decode = 0;
        if (!*s) {
            /* Preserve empty lines, including a removed alpha call. */
        } else if (!depth) {
            if (main_seen) goto unknown;
            if (!strcmp(s, "void main()") || !strcmp(s, "void main() {")) {
                if (s != p || !outputs || aliases) goto unknown;
                main_seen = 1;
                if (!strchr(s, '{')) {
                    if (strncmp(next, "{\n", 2)) goto unknown;
                    next[-1] = '\n'; next[1] = 0; next += 2;
                }
                depth = 1;
            } else if (!strcmp(s, "void void_alpha_test() {")) {
                /* The only permitted helper. Its locals remain in their own block. */
                if (alpha || !nl || s != p) goto unknown;
                alpha = next - 2;
                next[-1] = '\n';
                char *end = strstr(next, "\n}\n");
                if (!end) goto unknown;
                end[2] = 0;
                if (!srgb_flat_alpha(next)) goto unknown;
                next = end + 3;
                p = end + 2;
            } else if (!srgb_flat_decl(s, &outputs, &aliases)) goto unknown;
        } else if (!strcmp(s, "}")) {
            --depth;
        } else if (!strcmp(s, "void_alpha_test();")) {
            if (!alpha || called || depth != 1 || strncmp(next, "}\n", 2)) goto unknown;
            if (cap - (size_t)(w - text) < strlen(alpha) + (size_t)(s - p) + 1024) goto unknown;
            called = 1;
            memcpy(w, p, (size_t)(s - p)); w += s - p;
            w += sprintf(w, "%s\n", alpha);
            continue;
        } else if (!strcmp(s, "} else {")) {
            if (depth < 2) goto unknown;
        } else if (!strcmp(s, "for (int rep1 = 0; rep1 < ps_i0.x; rep1++) {")) {
            ++depth;
        } else {
            /* No local declaration may shadow an output, its alias, or an alpha uniform.
             * Require braced control flow around every sample and the alpha tail. */
            size_t n = strlen(s);
            if (strpbrk(s, "#}[]") || strstr(s, "void_alpha_test") || strstr(s, "++") || strstr(s, "--")) goto unknown;
            if (!strncmp(s, "if (", 4)) {
                if (strstr(s, "texture") || strstr(s, "ps_s") || strchr(s, '=')) goto unknown;
                if (!strcmp(s + n - 3, ") {") && !strchr(s, ';') && strchr(s, '{') == s + n - 1) ++depth;
                else if (n < 10 || strcmp(s + n - 10, ") discard;") || strchr(s, '{') || strchr(s, ';') != s + n - 1) goto unknown;
            } else {
                if (strchr(s, '{') || strchr(s, ';') != s + n - 1) goto unknown;
                if (!strncmp(s, "ps_r", 4) || !strncmp(s, "ps_oC", 5)) {
                    decode = srgb_flat_assignment(s, key, dest);
                    if (decode < 0) goto unknown;
                } else if (strstr(s, "texture") || strstr(s, "ps_s")) goto unknown;
                else if (strncmp(s, "ps_oDepth = ", 12) &&
                    strcmp(s, "vec4 ps_vPos = vec4(gl_FragCoord.x, (gl_FragCoord.y * vposFlip.x) + vposFlip.y, gl_FragCoord.z, gl_FragCoord.w);") &&
                    strcmp(s, "float ps_vFace = gl_FrontFacing ? 1.0 : -1.0;") &&
                    strcmp(s, "discard;")) goto unknown;
            }
        }
        size_t length = strlen(p);
        if (cap - (size_t)(w - text) < length + 1280) goto unknown;
        memcpy(w, p, length); w += length;
        if (decode) w += sprintf(w, " { highp vec3 port_flat = clamp(%s.rgb, 0.0, 1.0); %s.rgb = mix(pow((port_flat + 0.055) / 1.055, vec3(2.4)), port_flat / 12.92, lessThanEqual(port_flat, vec3(0.04045))); }", dest, dest);
        if (nl) *w++ = '\n';
    }
    if (depth || !main_seen || !!alpha != called) goto unknown;
    for (unsigned i = 0; i < 4; ++i) {
        char name[] = "ps_oC0";
        name[5] += (char)i;
        if (!(outputs & (1u << i)) && strstr(source, name)) goto unknown;
    }
    *w = 0;
    free(flat);
    if (filter) {
        char *filtered = boa_filter_source(text, key);
        free(text); text = filtered;
        if (!text) return NULL;
    }
    if (key & (1u << 20)) {
        char *debanded = boa_deband_source(text, !!(key & (1u << 16)));
        free(text); text = debanded;
        if (!text) return NULL;
    }
    if ((filter || (key & (1u << 20))) && (key & 0xF0000u)) {
        /* The picture wrappers allocate only enough space for their own text. */
        char *larger = realloc(text, strlen(text) + 1024);
        if (!larger) { free(text); return NULL; }
        text = larger;
    }
    if (key & 0xF0000u) {
        char *last = strrchr(text, '}');
        if (!last) { free(text); return NULL; }
        w = last;
        for (unsigned i = 0; i < 4; ++i) if (key & (1u << (16 + i))) {
            char output[32]; snprintf(output, sizeof output, "ps_oC%u", i);
            if (strstr(source, output)) w += sprintf(w,
                "{ highp vec3 port_flat = clamp(%s.rgb, 0.0, 1.0); %s.rgb = mix(1.055 * pow(port_flat, vec3(1.0 / 2.4)) - 0.055, 12.92 * port_flat, lessThanEqual(port_flat, vec3(0.0031308))); }\n", output, output);
        }
        strcpy(w, "}\n");
    }
    return text;
unknown:
    free(flat); free(text); return NULL;
}

char *d3d_gl_srgb_source(const char *source, uint32_t key)
{
    if ((key & (1u << 22)) && (key & ((1u << 20) | (1u << 21) | (1u << 23)))) return srgb_flat_source(source, key);
    if (key & ((1u << 21) | (1u << 23))) {
        char *text = boa_filter_source(source, key);
        char *result = d3d_gl_srgb_source(text, key & ~((1u << 21) | (1u << 23)));
        free(text); return result;
    }
    if (key & 1u << 20) {
        char *text = boa_deband_source(source, !!(key & 1u << 16));
        char *result = d3d_gl_srgb_source(text, key & ~(1u << 20));
        free(text); return result;
    }
    if (key & 1u << 30) {
        static const char own[] = "texelFetch(ps_s3, ivec2(gl_FragCoord.xy), 0)";
        const char *at = strstr(source, "texture2D(ps_s3,"), *end = at;
        unsigned depth = 0;
        if (at) do { depth += *end == '('; depth -= *end == ')'; } while (*++end && (depth || end[-1] != ')'));
        char *text = malloc(strlen(source) + sizeof own);
        if (!text) void_fatal("Cannot allocate GLES depth variant");
        if (at) sprintf(text, "%.*s%s%s", (int)(at - source), source, own, end);
        else strcpy(text, "s3 is not read");          /* does not compile: the caller goes back to the game's shader */
        char *result = d3d_gl_srgb_source(text, key & ~(1u << 30));
        free(text);
        return result;
    }
    if (key & 1u << 29) {
        char *text = fade_source(source), *result = d3d_gl_srgb_source(text, key & ~(1u << 29));
        free(text);
        return result;
    }
    if (key & 1u << 26) {
        char *text = sun_source(source), *result = d3d_gl_srgb_source(text, key & ~(1u << 26));
        free(text);
        return result;
    }
    if (key & 1u << 27) {
        char *text = blur_source(source), *result = d3d_gl_srgb_source(text, key & ~(1u << 27));
        free(text);
        return result;
    }
    if (key >> 24 & 3u) {
        char *text = depth_left_source(source, key >> 24 & 3u), *result = d3d_gl_srgb_source(text, key & ~(3u << 24));
        free(text);
        return result;
    }
    if (key & 1u << 28) {
        static const char written[] = "#define ps_oDepth gl_FragDepth", kept[] = "float port_depth;\n#define ps_oDepth port_depth";
        const char *at = strstr(source, written);
        char *text = malloc(strlen(source) + sizeof kept);
        if (!text) void_fatal("Cannot allocate GLES depth variant");
        if (at) sprintf(text, "%.*s%s%s", (int)(at - source), source, kept, at + sizeof written - 1);
        else strcpy(text, "depth is not written");   /* does not compile: the caller goes back to the game's shader */
        char *result = d3d_gl_srgb_source(text, key & ~(1u << 28));
        free(text);
        return result;
    }
    if (key & (1u << 22)) return srgb_flat_source(source, key);
    if (!key) return strdup(source);
    const char *mainp = strstr(source, "void main(");
    if (!mainp) void_fatal("GLES sRGB variant has no main");
    size_t n = strlen(source);
    char *body = malloc(n * 3 + 1024);
    unsigned char *closes = calloc(n + 1, 1);
    if (!body || !closes) void_fatal("Cannot allocate GLES sRGB variant");
    char *w = body;
    for (const char *p = source; *p; ++p) {
        /* Wrap the complete filtered result before any swizzle/modifier.
         * Track closing parentheses so nested sample coordinates work too. */
        if ((key & 0xffffu) && !strncmp(p, "texture", 7) &&
            (p == source || (!isalnum((unsigned char)p[-1]) && p[-1] != '_'))) {
            const char *q = p + 7;
            while (isalnum((unsigned char)*q) || *q == '_') ++q;
            while (isspace((unsigned char)*q)) ++q;
            /* Size/query/gather return values are not D3D texture samples. */
            int sample = strncmp(p, "textureSize", 11) && strncmp(p, "textureQuery", 12) &&
                strncmp(p, "textureGather", 13);
            if (sample && *q == '(') {
                const char *open = q++;
                while (isspace((unsigned char)*q)) ++q;
                unsigned s = 16; int consumed = 0;
                if (sscanf(q, "ps_s%u%n", &s, &consumed) != 1 || !consumed) {
                    consumed = 0;
                    if (sscanf(q, "ff_s%u%n", &s, &consumed) != 1) consumed = 0;
                }
                const char *comma = q + consumed;
                while (isspace((unsigned char)*comma)) ++comma;
                if (consumed && *comma == ',' && s < 16 && (key & (1u << s))) {
                    unsigned depth = 1;
                    q = open + 1;
                    while (*q && depth) {
                        if (*q == '(') ++depth;
                        if (*q == ')') --depth;
                        if (depth) ++q;
                    }
                    if (depth) void_fatal("GLES sRGB variant has an unterminated sample");
                    ++closes[q - source];
                    w += sprintf(w, "port_srgb_read(");
                }
            }
        }
        if (p == mainp) {
            w += sprintf(w, "void port_srgb_main(");
            p += strlen("void main(") - 1;
            continue;
        }
        *w++ = *p;
        for (unsigned i = 0; i < closes[p - source]; ++i) *w++ = ')';
    }
    *w = 0;
    free(closes);
    const char *helpers =
        "highp vec3 port_srgb_encode(highp vec3 c) {\n"
        " c = clamp(c, 0.0, 1.0);\n"
        " return mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, 12.92 * c, lessThanEqual(c, vec3(0.0031308)));\n}\n"
        "highp vec4 port_srgb_read(highp vec4 c) {\n"
        " highp vec3 v = clamp(c.rgb, 0.0, 1.0);\n"
        " c.rgb = mix(pow((v + 0.055) / 1.055, vec3(2.4)), v / 12.92, lessThanEqual(v, vec3(0.04045)));\n"
        " return c;\n}\n";
    /* Helpers must follow #version and precision declarations. Before main
     * also places them ahead of any generated wrappers that call them. */
    char *declared = cdr_insert_before(body, "precision ",
        "highp vec4 port_srgb_read(highp vec4 c);\n");
    char *out = cdr_insert_before(declared, "void port_srgb_main(", helpers);
    free(declared);
    free(body);
    size_t length = strlen(out);
    char *final = realloc(out, length + 1024);
    if (!final) void_fatal("Cannot allocate GLES sRGB main");
    w = final + length;
    w += sprintf(w, "\nvoid main() {\n port_srgb_main();\n");
    for (unsigned i = 0; i < 4; ++i) if (key & (1u << (16 + i))) {
        char output[32];
        snprintf(output, sizeof output, "ps_oC%u", i);
        if (strstr(source, output)) w += sprintf(w, " %s.rgb = port_srgb_encode(%s.rgb);\n", output, output);
        else if (!i && strstr(source, "ff_color"))
            w += sprintf(w, " ff_color.rgb = port_srgb_encode(ff_color.rgb);\n");
    }
    strcpy(w, "}\n");
    return final;
}

/* The shader that d3d_gl_srgb_source made this variant of (key bits 0..19), malloc'd; NULL: not such a text. */
char *d3d_gl_srgb_plain(const char *text)
{
    static const char declared[] = "highp vec4 port_srgb_read(highp vec4 c);\n", helpers[] = "highp vec3 port_srgb_encode(highp vec3 c) {\n",
        renamed[] = "void port_srgb_main(", added[] = "\nvoid main() {\n port_srgb_main();\n", wrapped[] = "port_srgb_read(";
    const char *decl = strstr(text, declared), *help = decl ? strstr(decl, helpers) : NULL;
    const char *body = help ? strstr(help, renamed) : NULL, *end = body ? strstr(body, added) : NULL;
    if (!end) return NULL;
    size_t n = strlen(text) + 1;
    char *out = malloc(n), *w = out;
    unsigned char *closes = calloc(n, 1);
    if (!out || !closes) void_fatal("Cannot allocate GLES sRGB source");
    for (const char *p = text; p < end;) {
        if (p == decl) { p += sizeof declared - 1; continue; }
        if (p == help) { w += sprintf(w, "void main("); p = body + sizeof renamed - 1; continue; }
        if (*p == 'p' && !strncmp(p, wrapped, sizeof wrapped - 1)) {
            const char *q = p += sizeof wrapped - 1;
            for (unsigned depth = 1; q < end; ++q) {
                depth += *q == '('; depth -= *q == ')';
                if (!depth) break;
            }
            closes[q - text] = 1;
            continue;
        }
        if (!closes[p - text]) *w++ = *p;
        ++p;
    }
    *w = 0;
    free(closes);
    return out;
}
