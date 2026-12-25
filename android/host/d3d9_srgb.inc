/* GLES-only, compile-time variants for DX9-class sRGB conversion. All helpers
 * use highp explicitly; neither conversion ever changes the sampled alpha. */
#include "d3d9_glfade.inc"
#include "d3d9_glblur.inc"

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

char *d3d_gl_srgb_source(const char *source, uint32_t key)
{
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
