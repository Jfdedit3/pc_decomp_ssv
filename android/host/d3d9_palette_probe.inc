/* Once per process, in a program builder's private context. */
static GLuint palette_probe_shader(GLenum kind, const char *text)
{
    GLuint s = (glCreateShader)(kind);
    (glShaderSource)(s, 1, &text, NULL);
    (glCompileShader)(s);
    GLint ok = 0;
    (glGetShaderiv)(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { (glDeleteShader)(s); return 0; }
    return s;
}

static atomic_int palette_probe_done;
static char palette_probe_path[1200];
static int palette_probe_version;

/* Render thread: read-only driver identity, no file access. */
static void palette_probe_prepare(void)
{
    int version = palette_probe_version = d3d_gl_gles_minor() ? 310 : 300;
    uint64_t driver = (UINT64_C(14695981039346656037) ^ (unsigned)version) * UINT64_C(1099511628211);
    const GLenum names[] = { GL_VENDOR, GL_RENDERER, GL_VERSION, GL_SHADING_LANGUAGE_VERSION };
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; ++i) {
        const uint8_t *s = (glGetString)(names[i]);
        if (s) for (; *s; ++s) driver = (driver ^ *s) * UINT64_C(1099511628211);
        driver = (driver ^ 0) * UINT64_C(1099511628211);
    }
    int n = snprintf(palette_probe_path, sizeof palette_probe_path, "%s/palette-probe-v2-%016llx", void_cache_dir(),
        (unsigned long long)driver);
    if (n < 0 || n >= (int)sizeof palette_probe_path) palette_probe_path[0] = 0;
}

/* Pack thread: a hit needs no context or shader compilation. */
static int palette_probe_cached(void)
{
    char line[768];
    FILE *saved = palette_probe_path[0] ? fopen(palette_probe_path, "r") : NULL;
    if (saved) {
        char *read = fgets(line, sizeof line, saved);
        fclose(saved);
        if (read && !strncmp(line, "[palette-probe] ok=1 ", 21) && strchr(line, '\n')) {
            line[strcspn(line, "\r\n")] = 0;
            atomic_store(&palette_probe_done, 1);
            void_log("%s cached=1", line);
            return 1;
        }
    }
    return 0;
}

static void palette_precision_probe(void)
{
    if (atomic_exchange(&palette_probe_done, 1)) return;
    uint64_t start = void_perf_now_ns();
    int version = palette_probe_version;
    const char *cache = palette_probe_path;
    int cache_ok = cache[0] != 0;
    char line[768];
    FILE *saved;
    GLuint programs[6] = {0}, texture = 0, buffer = 0, vao = 0;
    unsigned different[6] = {0}, wrong_row[6] = {0}, checked = 0;
    const unsigned widths[] = {6, 27, 42, 69, 279, 348};
    char fragment[192];
    snprintf(fragment, sizeof fragment, "#version %d es\nprecision highp float;out vec4 c;void main(){c=vec4(1);}", version);
    const char *precision[] = {"", "precision highp sampler2D;", "precision mediump sampler2D;",
        "precision lowp sampler2D;", "precision highp sampler2D;", "precision highp sampler2D;"};
    float input[348 * 4];
    int ok = 0;
    for (unsigned mode = 0; mode < 6; ++mode) {
        char vertex[1024];
        snprintf(vertex, sizeof vertex, "#version %d es\nprecision highp float;precision highp int;\n%s\n"
            "uniform sampler2D s;uniform highp vec3 c40;out highp vec4 result;"
            "void main(){float piece=float(gl_VertexID/3);float row=float(gl_VertexID%%3);"
            "%s float u=piece*c40.x+c40.y+row*c40.z;"
            "result=textureLod(s,vec2(u,0.5),0.0);gl_Position=vec4(0,0,0,1);}",
            version, precision[mode], mode == 4 ? "mediump" : mode == 5 ? "lowp" : "highp");
        GLuint vs = palette_probe_shader(GL_VERTEX_SHADER, vertex);
        GLuint ps = palette_probe_shader(GL_FRAGMENT_SHADER, fragment);
        GLuint p = programs[mode] = (glCreateProgram)();
        if (vs && ps && p) {
            (glAttachShader)(p, vs); (glAttachShader)(p, ps);
            const char *varying = "result";
            (glTransformFeedbackVaryings)(p, 1, &varying, GL_INTERLEAVED_ATTRIBS);
            (glLinkProgram)(p);
        }
        if (vs) (glDeleteShader)(vs);
        if (ps) (glDeleteShader)(ps);
        GLint linked = 0;
        if (p) (glGetProgramiv)(p, GL_LINK_STATUS, &linked);
        if (!linked) goto finish;
    }
    (glGenVertexArrays)(1, &vao); (glBindVertexArray)(vao);
    (glGenTextures)(1, &texture); (glBindTexture)(GL_TEXTURE_2D, texture);
    (glTexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    (glTexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    (glTexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    (glGenBuffers)(1, &buffer);
    (glBindBuffer)(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    (glBindBufferBase)(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    for (unsigned test = 0; test < sizeof widths / sizeof widths[0]; ++test) {
        unsigned width = widths[test];
        for (unsigned i = 0; i < width; ++i) {
            input[4*i] = (float)i;
            input[4*i+1] = (float)i + 0.1234567f;
            input[4*i+2] = i & 1 ? -1000000.5f : 1000000.5f;
            input[4*i+3] = 1.234567f;
        }
        (glTexImage2D)(GL_TEXTURE_2D, 0, GL_RGBA32F, width, 1, 0, GL_RGBA, GL_FLOAT, input);
        (glBufferData)(GL_TRANSFORM_FEEDBACK_BUFFER, width * 16u, NULL, GL_DYNAMIC_READ);
        for (unsigned mode = 0; mode < 6; ++mode) {
            GLuint p = programs[mode];
            (glUseProgram)(p);
            (glUniform1i)((glGetUniformLocation)(p, "s"), 0);
            (glUniform3f)((glGetUniformLocation)(p, "c40"), 3.0f/width, 0.5f/width, 1.0f/width);
            (glEnable)(GL_RASTERIZER_DISCARD);
            (glBeginTransformFeedback)(GL_POINTS);
            (glDrawArrays)(GL_POINTS, 0, width);
            (glEndTransformFeedback)();
            (glDisable)(GL_RASTERIZER_DISCARD);
            const float *out = (glMapBufferRange)(GL_TRANSFORM_FEEDBACK_BUFFER, 0, width * 16u, GL_MAP_READ_BIT);
            if (!out) goto finish;
            for (unsigned i = 0; i < width * 4u; ++i) different[mode] += memcmp(out+i, input+i, 4) != 0;
            for (unsigned i = 0; i < width; ++i) wrong_row[mode] += out[4*i] != input[4*i];
            if (!(glUnmapBuffer)(GL_TRANSFORM_FEEDBACK_BUFFER)) goto finish;
        }
        checked += width * 4u;
    }
    ok = 1;
finish:
    {
        GLenum error = (glGetError)();
        snprintf(line, sizeof line, "[palette-probe] ok=%d glsl=%d widths=6,27,42,69,279,348 components=%u diff(default,highp,medium,low,mediumUV,lowUV)=%u,%u,%u,%u,%u,%u wrongrow=%u,%u,%u,%u,%u,%u glerr=%04X cold_ms=%.1f",
            ok && !error, version, checked, different[0], different[1], different[2], different[3], different[4], different[5],
            wrong_row[0], wrong_row[1], wrong_row[2], wrong_row[3], wrong_row[4], wrong_row[5], error,
            (void_perf_now_ns() - start) / 1e6);
        void_log("%s cached=0", line);
        if (ok && !error && cache_ok) {
            char temporary[1220];
            snprintf(temporary, sizeof temporary, "%s.part", cache);
            saved = fopen(temporary, "w");
            if (saved) {
                int written = fprintf(saved, "%s\n", line);
                int closed = fclose(saved);
                if (written > 0 && !closed) rename(temporary, cache);
                else unlink(temporary);
            }
        }
    }
    (glUseProgram)(0);
    (glBindBufferBase)(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
    (glDeleteBuffers)(1, &buffer); (glDeleteTextures)(1, &texture); (glDeleteVertexArrays)(1, &vao);
    for (unsigned i = 0; i < 6; ++i) if (programs[i]) (glDeleteProgram)(programs[i]);
}
