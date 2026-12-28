/* Small static vertex and index buffers share GL buffers of 2 MiB (userdata option gl-arena, default 1; 0 = one GL
 * buffer each, as before). A race has about 7700 of them, and nearly every draw binds other ones. The Mali driver finds
 * a buffer by its name in a table and then walks to the object: three reads that miss the caches, for every bind, and
 * some more in the draw. With a few dozen names these stay in the cache, and neighbours often need no bind at all.
 *
 * What a draw reads is the same bytes at another place. Rules that keep it so:
 * - a piece is written only while no draw has read it (d3d_buffer.arena_drawn). A write after that, or a lock that is
 *   tracked by pages, moves the buffer into a GL buffer of its own for good (arena_leave);
 * - a freed piece is given out again only when the GPU has finished the frame that was open (d3d_gl_frames_done: the
 *   fences of the streaming ring, without which nothing goes here; nor without base vertex and vertex binding, GLES 3.1).
 * Render thread only. Included by d3d9_resource.c. */
extern uint32_t d3d_gl_frames_sent, d3d_gl_frames_done;      /* d3d9_gl.c, ring_frame_end */
int d3d_gl_ring_active(void);
#define ARENA_BLOCK_BYTES (2u << 20)
#define ARENA_LARGEST (256u << 10)
#define ARENA_BLOCKS 256u
#define ARENA_ALIGN 64u
#define ARENA_SPARE 4u
typedef struct { uint32_t at, size; } arena_piece;
typedef struct {
    GLuint gl;
    uint32_t largest;               /* no free piece is larger; may be too high */
    unsigned count, room;           /* free pieces, in order of their place */
    arena_piece *free;
} arena_block;
static arena_block arena_blocks[ARENA_BLOCKS];
static unsigned arena_failures;
static uint32_t arena_retry_frame;
static unsigned arena_failure_context;
static unsigned arena_last;         /* the block that gave the last piece */
typedef struct { uint32_t frame, at, size; unsigned block; } arena_waiting;
static arena_waiting *arena_wait;   /* freed pieces the GPU may still read, oldest first */
static unsigned arena_wait_count, arena_wait_room;

static int arena_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *text = getenv("SS_GL_ARENA");
        on = (!text || !*text || atoi(text) != 0) && gl_lean;
        void_log("[gl] shared static buffers %d", on);
    }
    return on && d3d_gl_ring_active();
}

/* Give a piece back to its block, joined with free neighbours. */
static void arena_give(unsigned block, uint32_t at, uint32_t size)
{
    arena_block *k = &arena_blocks[block];
    unsigned i = 0, hi = k->count;
    while (i < hi) {
        unsigned mid = (i + hi) / 2;
        if (k->free[mid].at < at) i = mid + 1;
        else hi = mid;
    }
    int left = i && k->free[i - 1].at + k->free[i - 1].size == at, right = i < k->count && at + size == k->free[i].at;
    if (left) {
        k->free[i - 1].size += size;
        if (right) {
            k->free[i - 1].size += k->free[i].size;
            memmove(&k->free[i], &k->free[i + 1], (k->count - i - 1) * sizeof *k->free);
            --k->count;
        }
        size = k->free[i - 1].size;
    } else if (right) {
        k->free[i].at = at;
        size = k->free[i].size += size;
    } else {
        if (k->count == k->room) {
            unsigned room = k->room ? k->room * 2 : 16;
            arena_piece *p = (arena_piece *)realloc(k->free, room * sizeof *p);
            if (!p) return;                       /* the piece is lost, nothing else */
            k->free = p; k->room = room;
        }
        memmove(&k->free[i + 1], &k->free[i], (k->count - i) * sizeof *k->free);
        k->free[i] = (arena_piece){ at, size };
        ++k->count;
    }
    if (size > k->largest) k->largest = size;
}

/* Pieces freed in frames that the GPU has finished. */
static void arena_collect(void)
{
    unsigned n = 0;
    while (n < arena_wait_count && (int32_t)(d3d_gl_frames_done - arena_wait[n].frame) >= 0) {
        arena_give(arena_wait[n].block, arena_wait[n].at, arena_wait[n].size);
        ++n;
    }
    if (!n) return;
    arena_wait_count -= n;
    memmove(arena_wait, arena_wait + n, arena_wait_count * sizeof *arena_wait);
    /* After a track the menus need a tenth of the blocks: the ones with no piece in use go back to the driver, but for a few. */
    unsigned spare = 0;
    for (arena_block *k = arena_blocks; k < arena_blocks + ARENA_BLOCKS; ++k) {
        if (!k->gl || k->count != 1 || k->free[0].size != ARENA_BLOCK_BYTES || ++spare <= ARENA_SPARE) continue;
        d3d_gl_forget_buffer(k->gl);
        glDeleteBuffers(1, &k->gl);
        k->gl = 0; k->count = 0; k->largest = 0;
        d3d_shader_memory_freed();
    }
}

/* The memory report counts what the buffers hold; this is what the blocks take from the driver. */
static void arena_report(void)
{
    unsigned blocks = 0;
    uint64_t unused = 0, waiting = 0;
    for (unsigned at = 0; at < ARENA_BLOCKS; ++at) if (arena_blocks[at].gl) {
        ++blocks;
        for (unsigned i = 0; i < arena_blocks[at].count; ++i) unused += arena_blocks[at].free[i].size;
    }
    for (unsigned i = 0; i < arena_wait_count; ++i) waiting += arena_wait[i].size;
    void_log("[gpumem] shared static buffers: %u blocks, bytes=%llu unused=%llu waiting=%llu", blocks,
        (unsigned long long)blocks * ARENA_BLOCK_BYTES, (unsigned long long)unused, (unsigned long long)waiting);
}

/* Render thread, only after glFinish: keep live pieces and release every empty block. */
void d3d_gl_trim_arenas(void)
{
    arena_report();
    uint32_t done = d3d_gl_frames_done;
    d3d_gl_frames_done = d3d_gl_frames_sent + 1u;
    arena_collect();
    d3d_gl_frames_done = done;
    for (arena_block *k = arena_blocks; k < arena_blocks + ARENA_BLOCKS; ++k) {
        if (!k->gl || k->count != 1 || k->free[0].size != ARENA_BLOCK_BYTES) continue;
        d3d_gl_forget_buffer(k->gl);
        glDeleteBuffers(1, &k->gl);
        k->gl = 0; k->count = 0; k->largest = 0;
        d3d_shader_memory_freed();
        free(k->free); k->free = NULL; k->room = 0;
    }
    arena_report();
}

/* A place for b in one of the blocks; 0 = it needs its own GL buffer. */
static int arena_take(d3d_buffer *b)
{
    if ((b->usage & D3DUSAGE_DYNAMIC) || b->size > ARENA_LARGEST || !arena_on()) return 0;
    uint32_t size = (b->size + ARENA_ALIGN - 1u) & ~(ARENA_ALIGN - 1u);
    arena_collect();
    for (unsigned n = 0; n < ARENA_BLOCKS; ++n) {
        unsigned at = (arena_last + n) % ARENA_BLOCKS;
        arena_block *k = &arena_blocks[at];
        if (!k->gl || k->largest < size) continue;
        uint32_t largest = 0;
        for (unsigned i = 0; i < k->count; ++i) {
            arena_piece *p = &k->free[i];
            if (p->size < size) { if (p->size > largest) largest = p->size; continue; }
            b->gl = k->gl; b->gl_at = p->at; b->arena = (uint16_t)(at + 1); b->arena_filled = b->arena_drawn = 0;
            p->at += size; p->size -= size;
            if (!p->size) { memmove(p, p + 1, (k->count - i - 1) * sizeof *p); --k->count; }
            arena_last = at;
            return 1;
        }
        k->largest = largest;
    }
    unsigned context = d3d_shader_retry_generation();
    if (arena_failure_context != context) { arena_failures = 0; arena_failure_context = context; }
    if (arena_failures && (int32_t)(d3d_gl_frames_sent - arena_retry_frame) < 0) return 0;
    for (unsigned at = 0; at < ARENA_BLOCKS; ++at) if (!arena_blocks[at].gl) {
        arena_block *k = &arena_blocks[at];
        d3d_gl_settle_errors();
        glGenBuffers(1, &k->gl);
        glBindBuffer(GL_COPY_WRITE_BUFFER, k->gl);
        glBufferData(GL_COPY_WRITE_BUFFER, ARENA_BLOCK_BYTES, NULL, GL_STATIC_DRAW);
        GLenum error = glGetError();
        if (error) {
            arena_retry_frame = d3d_gl_frames_sent + 60u;
            unsigned count = ++arena_failures;
            if (count == 1 || count == 10 || count == 100)
                void_log("[gl] arena storage failed: %04X; standalone buffers for 60 frames, failures=%u", error, count);
            d3d_gl_forget_buffer(k->gl);
            glDeleteBuffers(1, &k->gl);
            k->gl = 0;
            return 0;
        }
        arena_failures = 0;
        k->count = 0; k->largest = 0;
        arena_give(at, 0, ARENA_BLOCK_BYTES);
        if (!k->count) { glDeleteBuffers(1, &k->gl); k->gl = 0; return 0; }
        arena_last = at;
        return arena_take(b);
    }
    return 0;
}

/* b does not use its piece any more. */
static void arena_drop(d3d_buffer *b)
{
    unsigned block = b->arena - 1u;
    uint32_t size = (b->size + ARENA_ALIGN - 1u) & ~(ARENA_ALIGN - 1u);
    if (arena_wait_count == arena_wait_room) {
        unsigned room = arena_wait_room ? arena_wait_room * 2 : 256;
        arena_waiting *p = (arena_waiting *)realloc(arena_wait, room * sizeof *p);
        if (p) { arena_wait = p; arena_wait_room = room; }
    }
    if (arena_wait_count < arena_wait_room)
        arena_wait[arena_wait_count++] = (arena_waiting){ d3d_gl_frames_sent + 1u, b->gl_at, size, block };
    b->arena = 0; b->gl = 0; b->gl_at = 0;
}

/* Into a GL buffer of its own, with all bytes of the guest copy. */
static void arena_leave(d3d_buffer *b)
{
    arena_drop(b);
    glGenBuffers(1, &b->gl);
    glBindBuffer(GL_COPY_WRITE_BUFFER, b->gl);
    glBufferData(GL_COPY_WRITE_BUFFER, b->size, GPTR(BUF_RT(b)->rt_shadow), GL_STATIC_DRAW);
}

static void arena_write(d3d_buffer *b, uint32_t lo, uint32_t length, const uint8_t *src)
{
    glBindBuffer(GL_COPY_WRITE_BUFFER, b->gl);
    void *dst = glMapBufferRange(GL_COPY_WRITE_BUFFER, b->gl_at + lo, length, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (dst) {
        memcpy(dst, src, length);
        glUnmapBuffer(GL_COPY_WRITE_BUFFER);
    } else {
        glBufferSubData(GL_COPY_WRITE_BUFFER, b->gl_at + lo, length, src);
    }
}
