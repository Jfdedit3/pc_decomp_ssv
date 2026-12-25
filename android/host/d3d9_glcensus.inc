/* Opt-in count of the GLES calls of the D3D9 files (userdata option gl-census=1): one log line every 300
 * frames, "name calls/repeated" per frame, where repeated = the call set a value that GL already held.
 * Included after the GL headers; d3d9_gl.c defines GL_CENSUS_OWNER and holds the counters. Off: one
 * predictable test per call. */
#ifndef VOID_D3D9_GLCENSUS_INC
#define VOID_D3D9_GLCENSUS_INC

#define GL_CENSUS_OPS(X) \
    X(Draw) X(Clear) X(Blit) X(BindFramebuffer) X(FramebufferAttach) X(CheckFramebuffer) X(DrawBuffers) X(Invalidate) \
    X(UseProgram) X(Uniform4fv) X(UniformOther) X(ActiveTexture) X(BindTexture) X(BindSampler) X(BindVertexArray) \
    X(BindBuffer) X(BindVertexBuffer) X(AttribFormat) X(AttribPointer) X(AttribArray) X(AttribDivisor) X(Attrib4f) X(Enable) X(DepthFunc) X(DepthMask) \
    X(BlendFunc) X(BlendEquation) X(BlendColor) X(CullFace) X(FrontFace) X(StencilFunc) X(StencilOp) X(StencilMask) \
    X(ColorMask) X(Scissor) X(Viewport) X(DepthRange) X(PolygonOffset) X(ClearValue) X(PixelStore) X(TexParameter) \
    X(BufferData) X(BufferSubData) X(MapBuffer) X(UnmapBuffer) X(TexSubImage) X(GenerateMipmap) X(Fence) X(ClientWait) \
    X(GetError) X(Get)
enum {
#define X(name) GLC_##name,
    GL_CENSUS_OPS(X)
#undef X
    GLC_COUNT
};
extern int gl_census_on;
void gl_census_count(int op);
void gl_census_bytes(int op, uint64_t bytes);
void gl_census_set(int op, uint32_t slot, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
void gl_census_bind(int op, uint32_t target, uint32_t name);
void gl_census_pointer(uint32_t index, uint32_t size, uint32_t type, uint32_t norm, uint32_t stride, uint64_t pointer);
void gl_census_vec4(int location, int count, const float *v);
void gl_census_delete(int op, int count, const uint32_t *names);

#ifdef GL_CENSUS_OWNER
int gl_census_on;
static const char *const gl_census_names[] = {
#define X(name) #name,
    GL_CENSUS_OPS(X)
#undef X
};
static uint32_t gl_census_calls[GLC_COUNT], gl_census_same[GLC_COUNT];
static uint64_t gl_census_sum[GLC_COUNT];
static uint32_t gl_census_vec4s, gl_census_vec4_same;
/* What GL holds: key = operation and slot (0 = free entry), value = hash of the arguments. A full table
 * starts over; the calls after that count as changes. */
#define GL_CENSUS_SLOTS 65536u
static struct { uint64_t key, value; } gl_census_held[GL_CENSUS_SLOTS];
static uint32_t gl_census_used, gl_census_unit, gl_census_vao, gl_census_program, gl_census_array;
static uint16_t gl_census_generation[6][4096];   /* a deleted name that comes back is a new object */

static void gl_census_reset(void)
{
    memset(gl_census_held, 0, sizeof gl_census_held);
    gl_census_used = 0;
}

static uint64_t gl_census_mix(uint64_t h, uint64_t v)
{
    h = (h ^ v) * UINT64_C(0xff51afd7ed558ccd);
    return h ^ (h >> 32);
}

static int gl_census_store(int op, uint64_t slot, uint64_t value)
{
    uint64_t key = ((uint64_t)(op + 1) << 56) | (slot & UINT64_C(0xffffffffffffff));
    uint32_t at = (uint32_t)(gl_census_mix(0x9e37, key) & (GL_CENSUS_SLOTS - 1u));
    while (gl_census_held[at].key && gl_census_held[at].key != key) at = (at + 1u) & (GL_CENSUS_SLOTS - 1u);
    int known = gl_census_held[at].key != 0;
    if (!known && gl_census_used >= GL_CENSUS_SLOTS / 4u * 3u) {
        gl_census_reset();
        return gl_census_store(op, slot, value);
    }
    if (!known) { ++gl_census_used; gl_census_held[at].key = key; }
    int same = known && gl_census_held[at].value == value;
    gl_census_held[at].value = value;
    return same;
}

static int gl_census_kind(int op)
{
    return op == GLC_BindTexture ? 0 : op == GLC_BindBuffer ? 1 : op == GLC_BindFramebuffer ? 2 : op == GLC_BindSampler ? 3 :
        op == GLC_UseProgram ? 4 : 5;
}

static uint64_t gl_census_name(int op, uint32_t name)
{
    return ((uint64_t)gl_census_generation[gl_census_kind(op)][name & 4095u] << 32) | name;
}

void gl_census_count(int op) { ++gl_census_calls[op]; }
void gl_census_bytes(int op, uint64_t bytes) { ++gl_census_calls[op]; gl_census_sum[op] += bytes; }

void gl_census_set(int op, uint32_t slot, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint64_t h = gl_census_mix(gl_census_mix(gl_census_mix(gl_census_mix(1, a), b), c), d), at = slot;
    if (op == GLC_AttribArray || op == GLC_AttribDivisor) at |= (uint64_t)gl_census_vao << 16;
    if (op == GLC_UniformOther) at |= (uint64_t)(gl_census_program & 0xffffffu) << 32;
    ++gl_census_calls[op];
    gl_census_same[op] += (uint32_t)gl_census_store(op, at, h);
}

void gl_census_bind(int op, uint32_t target, uint32_t name)
{
    uint64_t value = gl_census_mix(7, gl_census_name(op, name)), slot = target;
    ++gl_census_calls[op];
    if (op == GLC_BindFramebuffer && target == GL_FRAMEBUFFER) {
        int draw = gl_census_store(op, GL_DRAW_FRAMEBUFFER, value), read = gl_census_store(op, GL_READ_FRAMEBUFFER, value);
        gl_census_same[op] += (uint32_t)(draw && read);
        return;
    }
    if (op == GLC_ActiveTexture) gl_census_unit = name;
    if (op == GLC_BindVertexArray) gl_census_vao = name;
    if (op == GLC_UseProgram) gl_census_program = name;
    if (op == GLC_BindBuffer && target == GL_ARRAY_BUFFER) gl_census_array = name;
    if (op == GLC_BindTexture) slot |= (uint64_t)gl_census_unit << 32;
    if (op == GLC_BindBuffer && target == GL_ELEMENT_ARRAY_BUFFER) slot |= (uint64_t)gl_census_vao << 32;
    gl_census_same[op] += (uint32_t)gl_census_store(op, slot, value);
}

void gl_census_pointer(uint32_t index, uint32_t size, uint32_t type, uint32_t norm, uint32_t stride, uint64_t pointer)
{
    uint64_t h = gl_census_mix(gl_census_mix(3, gl_census_name(GLC_BindBuffer, gl_census_array)), pointer);
    h = gl_census_mix(gl_census_mix(h, ((uint64_t)size << 32) | type), ((uint64_t)norm << 32) | stride);
    ++gl_census_calls[GLC_AttribPointer];
    gl_census_same[GLC_AttribPointer] += (uint32_t)gl_census_store(GLC_AttribPointer, index | ((uint64_t)gl_census_vao << 16), h);
}

/* Per vec4 as well: a range can carry unchanged constants between changed ones. Element n of an array is
 * taken to be at location + n. */
void gl_census_vec4(int location, int count, const float *v)
{
    int same = 0;
    ++gl_census_calls[GLC_Uniform4fv];
    for (int i = 0; i < count; ++i) {
        uint64_t w[2];
        memcpy(w, v + 4 * i, 16);
        same += gl_census_store(GLC_Uniform4fv, (uint32_t)(location + i) | ((uint64_t)(gl_census_program & 0xffffffu) << 32),
            gl_census_mix(gl_census_mix(5, w[0]), w[1]));
    }
    gl_census_vec4s += (uint32_t)count;
    gl_census_vec4_same += (uint32_t)same;
    gl_census_same[GLC_Uniform4fv] += (uint32_t)(same == count);
}

void gl_census_delete(int op, int count, const uint32_t *names)
{
    for (int i = 0; i < count; ++i) if (names[i]) ++gl_census_generation[gl_census_kind(op)][names[i] & 4095u];
    if (op == GLC_UseProgram) gl_census_reset();   /* its uniforms */
}

/* Render thread, after a frame's last call. */
static void gl_census_present(uint32_t frame)
{
    static int state = -1;
    static uint32_t frames;
    if (state < 0) {
        const char *text = getenv("SS_GL_CENSUS");
        state = gl_census_on = text && *text && strcmp(text, "0");
        if (state) void_log("[gl-census] on: calls/repeated current value, per frame, every 300 frames");
        return;
    }
    if (!state || ++frames < 300) return;
    char line[1800];
    size_t n = 0;
    double f = frames, calls = 0, same = 0;
    line[0] = 0;
    for (int i = 0; i < GLC_COUNT; ++i) {
        calls += gl_census_calls[i];
        same += gl_census_same[i];
        if (!gl_census_calls[i] || n >= sizeof line - 80) continue;
        n += (size_t)snprintf(line + n, sizeof line - n, " %s %.1f/%.1f", gl_census_names[i], gl_census_calls[i] / f, gl_census_same[i] / f);
        if (gl_census_sum[i]) n += (size_t)snprintf(line + n, sizeof line - n, " (%.1f KiB)", (double)gl_census_sum[i] / 1024.0 / f);
    }
    void_log("[gl-census] frame %u: all %.1f/%.1f, vec4 %.1f/%.1f;%s", frame, calls / f, same / f, gl_census_vec4s / f,
        gl_census_vec4_same / f, line);
    memset(gl_census_calls, 0, sizeof gl_census_calls);
    memset(gl_census_same, 0, sizeof gl_census_same);
    memset(gl_census_sum, 0, sizeof gl_census_sum);
    gl_census_vec4s = gl_census_vec4_same = frames = 0;
}
#endif

/* --rt-check wraps the same names (d3d9_thread_check.inc) and keeps them: no census there. */
#ifndef VOID_RT_CHECK
static inline uint32_t gl_census_float(float x) { uint32_t u; memcpy(&u, &x, 4); return u; }
#define GLC_F(x) gl_census_float(x)
#define GLC(note, call) ((__builtin_expect(gl_census_on, 0) ? (note) : (void)0), call)
#define GLC_SET(op, slot, a, b, c, d, call) \
    GLC(gl_census_set(GLC_##op, (uint32_t)(slot), (uint32_t)(a), (uint32_t)(b), (uint32_t)(c), (uint32_t)(d)), call)
#define GLC_N(op, call) GLC(gl_census_count(GLC_##op), call)
#define GLC_B(op, bytes, call) GLC(gl_census_bytes(GLC_##op, (uint64_t)(bytes)), call)
#define GLC_BIND(op, target, name, call) GLC(gl_census_bind(GLC_##op, (uint32_t)(target), (uint32_t)(name)), call)
#define GLC_DEL(op, n, names, call) GLC(gl_census_delete(GLC_##op, (int)(n), names), call)

#define glDrawArrays(...) GLC_N(Draw, glDrawArrays(__VA_ARGS__))
#define glDrawArraysInstanced(...) GLC_N(Draw, glDrawArraysInstanced(__VA_ARGS__))
#define glDrawElements(...) GLC_N(Draw, glDrawElements(__VA_ARGS__))
#define glDrawElementsInstanced(...) GLC_N(Draw, glDrawElementsInstanced(__VA_ARGS__))
#define draw_bv_fn(...) GLC_N(Draw, draw_bv_fn(__VA_ARGS__))
#define draw_range_bv_fn(...) GLC_N(Draw, draw_range_bv_fn(__VA_ARGS__))
#define draw_instanced_bv_fn(...) GLC_N(Draw, draw_instanced_bv_fn(__VA_ARGS__))
#define glClear(...) GLC_N(Clear, glClear(__VA_ARGS__))
#define glBlitFramebuffer(...) GLC_N(Blit, glBlitFramebuffer(__VA_ARGS__))
#define glBindFramebuffer(t, f) GLC_BIND(BindFramebuffer, t, f, glBindFramebuffer(t, f))
#define glFramebufferTexture2D(...) GLC_N(FramebufferAttach, glFramebufferTexture2D(__VA_ARGS__))
#define glFramebufferTextureLayer(...) GLC_N(FramebufferAttach, glFramebufferTextureLayer(__VA_ARGS__))
#define glFramebufferRenderbuffer(...) GLC_N(FramebufferAttach, glFramebufferRenderbuffer(__VA_ARGS__))
#define glCheckFramebufferStatus(...) GLC_N(CheckFramebuffer, glCheckFramebufferStatus(__VA_ARGS__))
#define glDrawBuffers(...) GLC_N(DrawBuffers, glDrawBuffers(__VA_ARGS__))
#define glInvalidateFramebuffer(...) GLC_N(Invalidate, glInvalidateFramebuffer(__VA_ARGS__))
#define glUseProgram(p) GLC_BIND(UseProgram, 0, p, glUseProgram(p))
#define glUniform4fv(l, n, v) GLC(gl_census_vec4(l, (int)(n), v), glUniform4fv(l, n, v))
#define glUniform1i(l, x) GLC_SET(UniformOther, l, x, 0, 0, 1, glUniform1i(l, x))
#define glUniform1f(l, x) GLC_SET(UniformOther, l, GLC_F(x), 0, 0, 2, glUniform1f(l, x))
#define glUniform2f(l, x, y) GLC_SET(UniformOther, l, GLC_F(x), GLC_F(y), 0, 3, glUniform2f(l, x, y))
#define glUniform1iv(...) GLC_N(UniformOther, glUniform1iv(__VA_ARGS__))
#define glUniform4iv(...) GLC_N(UniformOther, glUniform4iv(__VA_ARGS__))
#define glActiveTexture(u) GLC_BIND(ActiveTexture, 0, u, glActiveTexture(u))
#define glBindTexture(t, x) GLC_BIND(BindTexture, t, x, glBindTexture(t, x))
#define glBindSampler(u, s) GLC_BIND(BindSampler, u, s, glBindSampler(u, s))
#define glBindVertexArray(v) GLC_BIND(BindVertexArray, 0, v, glBindVertexArray(v))
#define glBindBuffer(t, b) GLC_BIND(BindBuffer, t, b, glBindBuffer(t, b))
#define glBindVertexBuffer(...) GLC_N(BindVertexBuffer, glBindVertexBuffer(__VA_ARGS__))
#define glVertexAttribFormat(...) GLC_N(AttribFormat, glVertexAttribFormat(__VA_ARGS__))
#define glVertexAttribBinding(...) GLC_N(AttribFormat, glVertexAttribBinding(__VA_ARGS__))
#define glVertexBindingDivisor(...) GLC_N(AttribFormat, glVertexBindingDivisor(__VA_ARGS__))
#define glVertexAttribPointer(i, s, t, n, st, p) \
    GLC(gl_census_pointer(i, (uint32_t)(s), t, n, (uint32_t)(st), (uint64_t)(uintptr_t)(p)), glVertexAttribPointer(i, s, t, n, st, p))
#define glEnableVertexAttribArray(i) GLC_SET(AttribArray, i, 1, 0, 0, 0, glEnableVertexAttribArray(i))
#define glDisableVertexAttribArray(i) GLC_SET(AttribArray, i, 0, 0, 0, 0, glDisableVertexAttribArray(i))
#define glVertexAttribDivisor(i, d) GLC_SET(AttribDivisor, i, d, 0, 0, 0, glVertexAttribDivisor(i, d))
#define glVertexAttrib4f(i, x, y, z, w) GLC_SET(Attrib4f, i, GLC_F(x), GLC_F(y), GLC_F(z), GLC_F(w), glVertexAttrib4f(i, x, y, z, w))
#define glEnable(c) GLC_SET(Enable, c, 1, 0, 0, 0, glEnable(c))
#define glDisable(c) GLC_SET(Enable, c, 0, 0, 0, 0, glDisable(c))
#define glDepthFunc(f) GLC_SET(DepthFunc, 0, f, 0, 0, 0, glDepthFunc(f))
#define glDepthMask(m) GLC_SET(DepthMask, 0, m, 0, 0, 0, glDepthMask(m))
#define glBlendFunc(s, d) GLC_SET(BlendFunc, 0, s, d, s, d, glBlendFunc(s, d))
#define glBlendFuncSeparate(a, b, c, d) GLC_SET(BlendFunc, 0, a, b, c, d, glBlendFuncSeparate(a, b, c, d))
#define glBlendEquation(m) GLC_SET(BlendEquation, 0, m, m, 0, 0, glBlendEquation(m))
#define glBlendEquationSeparate(a, b) GLC_SET(BlendEquation, 0, a, b, 0, 0, glBlendEquationSeparate(a, b))
#define glBlendColor(a, b, c, d) GLC_SET(BlendColor, 0, GLC_F(a), GLC_F(b), GLC_F(c), GLC_F(d), glBlendColor(a, b, c, d))
#define glCullFace(f) GLC_SET(CullFace, 0, f, 0, 0, 0, glCullFace(f))
#define glFrontFace(f) GLC_SET(FrontFace, 0, f, 0, 0, 0, glFrontFace(f))
#define glStencilFuncSeparate(s, f, r, m) GLC_SET(StencilFunc, s, f, r, m, 0, glStencilFuncSeparate(s, f, r, m))
#define glStencilOpSeparate(s, a, b, c) GLC_SET(StencilOp, s, a, b, c, 0, glStencilOpSeparate(s, a, b, c))
#define glStencilMask(m) GLC_SET(StencilMask, 0, m, 0, 0, 0, glStencilMask(m))
/* One mask or all masks: repeats are not judged. */
#define glColorMask(...) GLC_N(ColorMask, glColorMask(__VA_ARGS__))
#define color_maski_fn(...) GLC_N(ColorMask, color_maski_fn(__VA_ARGS__))
#define glScissor(x, y, w, h) GLC_SET(Scissor, 0, x, y, w, h, glScissor(x, y, w, h))
#define glViewport(x, y, w, h) GLC_SET(Viewport, 0, x, y, w, h, glViewport(x, y, w, h))
#define glDepthRangef(n, f) GLC_SET(DepthRange, 0, GLC_F(n), GLC_F(f), 0, 0, glDepthRangef(n, f))
#define glPolygonOffset(f, u) GLC_SET(PolygonOffset, 0, GLC_F(f), GLC_F(u), 0, 0, glPolygonOffset(f, u))
#define glClearColor(a, b, c, d) GLC_SET(ClearValue, 0, GLC_F(a), GLC_F(b), GLC_F(c), GLC_F(d), glClearColor(a, b, c, d))
#define glClearDepthf(z) GLC_SET(ClearValue, 1, GLC_F(z), 0, 0, 0, glClearDepthf(z))
#define glClearStencil(s) GLC_SET(ClearValue, 2, s, 0, 0, 0, glClearStencil(s))
#define glPixelStorei(p, v) GLC_SET(PixelStore, p, v, 0, 0, 0, glPixelStorei(p, v))
#define glTexParameteri(...) GLC_N(TexParameter, glTexParameteri(__VA_ARGS__))
#define glBufferData(t, n, p, u) GLC_B(BufferData, n, glBufferData(t, n, p, u))
#define glBufferSubData(t, o, n, p) GLC_B(BufferSubData, n, glBufferSubData(t, o, n, p))
#define glMapBufferRange(t, o, n, f) GLC_B(MapBuffer, n, glMapBufferRange(t, o, n, f))
#define glUnmapBuffer(...) GLC_N(UnmapBuffer, glUnmapBuffer(__VA_ARGS__))
#define glTexSubImage2D(...) GLC_N(TexSubImage, glTexSubImage2D(__VA_ARGS__))
#define glTexSubImage3D(...) GLC_N(TexSubImage, glTexSubImage3D(__VA_ARGS__))
#define glCompressedTexSubImage2D(...) GLC_N(TexSubImage, glCompressedTexSubImage2D(__VA_ARGS__))
#define glGenerateMipmap(...) GLC_N(GenerateMipmap, glGenerateMipmap(__VA_ARGS__))
#define glFenceSync(...) GLC_N(Fence, glFenceSync(__VA_ARGS__))
#define glClientWaitSync(...) GLC_N(ClientWait, glClientWaitSync(__VA_ARGS__))
#define glGetError() GLC_N(GetError, glGetError())
#define glGetIntegerv(...) GLC_N(Get, glGetIntegerv(__VA_ARGS__))
#define glGetUniformLocation(...) GLC_N(Get, glGetUniformLocation(__VA_ARGS__))
#define glGetQueryObjectuiv(...) GLC_N(Get, glGetQueryObjectuiv(__VA_ARGS__))
#define glDeleteTextures(n, x) GLC_DEL(BindTexture, n, x, glDeleteTextures(n, x))
#define glDeleteBuffers(n, x) GLC_DEL(BindBuffer, n, x, glDeleteBuffers(n, x))
#define glDeleteFramebuffers(n, x) GLC_DEL(BindFramebuffer, n, x, glDeleteFramebuffers(n, x))
#define glDeleteSamplers(n, x) GLC_DEL(BindSampler, n, x, glDeleteSamplers(n, x))
#define glDeleteProgram(p) GLC(gl_census_delete(GLC_UseProgram, 1, &(uint32_t){p}), glDeleteProgram(p))
#endif
#endif
