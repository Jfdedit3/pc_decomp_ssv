/* Card textures that already hold the picture (option gles-cards). Included by d3d9_gl.c.
 *
 * The menus are made of cards: small RGBA8 textures with a picture and texts, laid on objects of the 3D scene. The game draws
 * every one of them again in every frame - 20 in the main menu, 47 with 4.5 million pixels in the track list, almost three
 * times the picture itself - and almost always the same as the frame before.
 * Here each of these passes is remembered as a list of hashes, one per clear or draw, over all that decides about its pixels:
 * render states, samplers and the content count of the textures read, the constants the shaders use, viewport, scissor and the
 * vertices themselves. While the operations of a pass are those of the last time, they are only noted. If the pass ends as it
 * did, the texture holds that picture already and nothing is drawn. At the first difference the noted operations are drawn
 * after all, in their order and with their own state and vertices, and the pass goes on as the game sends it.
 *
 * The depth buffer behind a card is shared by all of them and most passes clear it first. A pass left out can therefore owe
 * depth and stencil clears to a region of that buffer. Keep up to four such entries, recording separately which aspects have
 * really been cleared since; a partial clear can make a later draw in just that aspect and region safe. Only a real draw that
 * reaches uncleared lost content disables the optimization when the omitted pass also wrote depth/stencil. Passes with no
 * relevant clear or writes owe nothing. A texture whose picture changes in several frames in a row (the instruments of a race)
 * is left alone for a while. */
#define CARDS_DEFAULT 1
#define CARD_OPS 64
#define CARD_REGS 56
#define CARD_SLOTS 128
#define CARD_TAIL offsetof(d3d_state, viewport)
static volatile int gles_cards = -1;      /* option gles-cards */
typedef struct {
    uint64_t hash;
    const void *vs, *ps;                   /* NULL: a clear */
    uint16_t reg[CARD_REGS];               /* the constants its program reads: vertex ones, from regs_vs on pixel ones */
    uint16_t regs, regs_vs;
} card_op;
typedef struct {
    const d3d_surface *s;
    GLuint gl;
    int count, valid, misses;
    uint32_t nap, sleep_until;             /* frames */
    card_op *op;
} card;
typedef struct {
    int clear, vertices;
    uint32_t flags, color, stencil, stride;
    float z;
    size_t vertex;                         /* offset in card_bytes */
    d3d_surface *ds;
    uint32_t rs[256], ss[20][14];
    float reg[CARD_REGS][4];
    uint16_t regs, regs_vs, reg_at[CARD_REGS];
    uint8_t tail[sizeof(d3d_state) - CARD_TAIL];
} card_note;
typedef struct { int64_t x1, y1, x2, y2; } card_rect;
typedef struct {
    const d3d_surface *ds;
    card_note clear;
    d3d_surface *rt;
    card_rect area, ok[2];             /* depth and stencil, cleared since the pass was left out */
    int plain, nonplain_logged;
} card_owed;
static card cards[CARD_SLOTS];
static card *card_now;                    /* the pass at hand */
static int card_at, card_cleared;         /* its next operation, the clear flags it has had */
static int card_drawing;                  /* 1: it is drawn and written down, 0: only noted so far */
static d3d_surface *card_target;
static card_note *card_notes;
static uint8_t *card_bytes;
static size_t card_bytes_used, card_bytes_room;
static int card_busy, card_off;
static card_owed card_owed_table[4];
static int card_owed_count;
static uint64_t card_paid;
static uint32_t card_nonplain_logged;
static uint32_t card_content[4096];       /* writes to a texture, by GL name modulo 4096 */
static uint64_t card_left, card_drawn_late, card_seen;
int d3d_gl_card_held;                     /* operations are noted: the render thread asks before every record */
int d3d_shader_constants_read(uint16_t *reg, int room, int *vertex);     /* d3d9_shader.c */

static inline uint64_t card_mix(uint64_t h, const void *data, size_t bytes)
{
    const uint8_t *p = (const uint8_t *)data;
    for (; bytes >= 8; bytes -= 8, p += 8) {
        uint64_t x;
        memcpy(&x, p, 8);
        h = (h ^ x) * UINT64_C(0x9E3779B97F4A7C15);
        h ^= h >> 29;
    }
    if (bytes) {
        uint64_t x = 0;
        memcpy(&x, p, bytes);
        h = (h ^ x ^ (uint64_t)bytes << 56) * UINT64_C(0x9E3779B97F4A7C15);
        h ^= h >> 29;
    }
    return h;
}
#define CARD_MIX(h, x) card_mix(h, &(x), sizeof(x))

/* A texture is written, from the game's memory or by the GPU. */
static void card_make(void);
static void card_texture_written(GLuint tex)
{
    if (!tex) return;
    if (d3d_gl_card_held && !card_busy)
        for (int i = 0; i < card_at; ++i) {
            void *const *t = (void *const *)(const void *)(card_notes[i].tail + offsetof(d3d_state, textures) - CARD_TAIL);
            for (int k = 0; !card_notes[i].clear && k < 16; ++k) if (t[k] && ((const d3d_texture *)t[k])->gl == tex) { card_make(); goto made; }
        }
made:
    ++card_content[tex & 4095u];
}

/* A small texture has got its whole content from the game. The menus make one anew in every frame. */
void d3d_gl_card_uploaded(d3d_texture *t, const uint8_t *data, uint32_t pitch, uint32_t row, uint32_t rows)
{
    t->content_key = 0;
    if (gles_cards <= 0 || (uint64_t)row * rows > 65536u || pitch < row) return;
    uint32_t x[4] = { t->width, t->height, t->format, t->usage };
    uint64_t h = CARD_MIX(UINT64_C(0x13198A2E03707344), x);
    for (uint32_t y = 0; y < rows; ++y) h = card_mix(h, data + (size_t)y * pitch, row);
    t->content_key = h | 1u;
    t->content_at = card_content[t->gl & 4095u];
}

/* A texture that a noted draw reads, or a surface of it, is freed: that has to wait until the pass is over. */
#define CARD_KEPT 64
static struct { void (*fn)(void *); void *object; } card_kept[CARD_KEPT];
static int card_kept_count;
int d3d_gl_card_keeps(void (*fn)(void *), void *object, const d3d_texture *t)
{
    if (!d3d_gl_card_held || card_busy) return 0;
    for (int i = 0; i < card_at; ++i) {
        void *const *at = (void *const *)(const void *)(card_notes[i].tail + offsetof(d3d_state, textures) - CARD_TAIL);
        for (int k = 0; !card_notes[i].clear && k < 16; ++k) if (at[k] == (const void *)t) {
            if (card_kept_count == CARD_KEPT) { card_make(); return 0; }
            card_kept[card_kept_count].fn = fn;
            card_kept[card_kept_count++].object = object;
            return 1;
        }
    }
    return 0;
}

static void card_free_kept(void)
{
    int n = card_kept_count;
    card_kept_count = 0;
    for (int i = 0; i < n; ++i) card_kept[i].fn(&card_kept[i].object);
}

static int card_target_of(const d3d_device *d)
{
    const d3d_surface *s = d->rt[0];
    return s && s->format == 21 && s != d->backbuffer && s->container && !s->level && s->container->target == GL_TEXTURE_2D && s->container->levels == 1 &&
        !s->multisample && !d->rt[1] && !d->rt[2] && !d->rt[3] && s->width <= 1024 && s->height <= 512 && s->container->gl;
}

typedef struct {
    uint32_t primitive, start_vertex, vertex_count, base_vertex, start_index, up_stride;
    int indexed, up_index32;
    const void *up_vertices, *up_indices;
} card_call;

/* The vertices of a triangle list, one after the other, into card_bytes. Returns their stride, 0: not such a draw. */
static uint32_t card_vertices(const d3d_device *d, const card_call *a)
{
    const d3d_decl *decl = (const d3d_decl *)d->st.decl;
    const d3d_buffer *vb = (const d3d_buffer *)d->st.streams[0], *ib = (const d3d_buffer *)d->st.indices;
    uint32_t stride = a->up_vertices ? a->up_stride : d->st.stream_stride[0], count = a->vertex_count;
    if (a->primitive != 4 || !decl || !stride || stride > 256 || count > 6000 || (a->up_vertices && a->indexed && !a->up_indices)) return 0;
    if (!a->up_vertices && (!vb || (d->st.stream_freq[0] & 0xC0000000u) || (a->indexed && !ib))) return 0;
    for (int i = 0; i < decl->count; ++i) if (decl->elements[i].type < 17 && decl->elements[i].stream) return 0;
    size_t bytes = (size_t)count * stride;
    if (card_bytes_used + bytes > card_bytes_room) {
        size_t room = (card_bytes_used + bytes) * 2 + 65536;
        uint8_t *more = (uint8_t *)realloc(card_bytes, room);
        if (!more) return 0;
        card_bytes = more;
        card_bytes_room = room;
    }
    /* From here on: vertex i lies at `from + (its number + base) * stride`, and `end` is the end of the buffer (none for UP). */
    const uint8_t *from = a->up_vertices ? (const uint8_t *)a->up_vertices : (const uint8_t *)GPTR(BUF_RT(vb)->rt_shadow) + d->st.stream_offset[0];
    uint64_t end = a->up_vertices ? UINT64_MAX : vb->size > d->st.stream_offset[0] ? vb->size - d->st.stream_offset[0] : 0;
    uint8_t *to = card_bytes + card_bytes_used;
    if (!a->indexed) {
        uint64_t at = a->up_vertices ? 0 : (uint64_t)a->start_vertex * stride;
        if (at + bytes > end) return 0;
        memcpy(to, from + at, bytes);
        return stride;
    }
    uint32_t wide = a->up_vertices ? a->up_index32 ? 4u : 2u : ib->format == 102 ? 4u : 2u, base = a->up_vertices ? 0 : a->base_vertex;
    if (!a->up_vertices && ((uint64_t)a->start_index + count) * wide > ib->size) return 0;
    const uint8_t *index_at = a->up_vertices ? (const uint8_t *)a->up_indices : (const uint8_t *)GPTR(BUF_RT(ib)->rt_shadow) + (size_t)a->start_index * wide;
    for (uint32_t i = 0; i < count; ++i, to += stride) {
        uint32_t index = 0;
        memcpy(&index, index_at + i * wide, wide);
        uint64_t at = (uint64_t)(index + base) * stride;
        if (at + stride > end) return 0;
        memcpy(to, from + at, stride);
    }
    return stride;
}

/* Everything but the constants and the vertices. */
static uint64_t card_state_hash(d3d_device *d)
{
    uint64_t h = UINT64_C(0x243F6A8885A308D3);
    h = CARD_MIX(h, d->st.rs);
    h = CARD_MIX(h, d->st.viewport);
    h = CARD_MIX(h, d->st.viewport_z);
    h = CARD_MIX(h, d->st.scissor);
    h = CARD_MIX(h, d->ds);
    return h;
}

static uint64_t card_draw_hash(d3d_device *d, const card_op *o, uint32_t stride, size_t bytes)
{
    uint64_t h = card_state_hash(d);
    const d3d_decl *decl = (const d3d_decl *)d->st.decl;
    uint32_t read = srgb_pixel_samplers(d);
    h = CARD_MIX(h, d->st.vs);
    h = CARD_MIX(h, d->st.ps);
    h = card_mix(h, decl->elements, (size_t)decl->count * sizeof decl->elements[0]);
    h = CARD_MIX(h, stride);
    if (d->st.rs[152]) h = CARD_MIX(h, d->st.clip_planes);
    for (int i = 0; i < 16; ++i) if (read >> i & 1u) {
        const d3d_texture *t = (const d3d_texture *)d->st.textures[i];
        uint32_t x[4] = { (uint32_t)i, t ? t->gl : 0, t ? card_content[t->gl & 4095u] : 0, t ? (uint32_t)t->lod : 0 };
        if (t && t->content_key && t->content_at == x[2]) { memcpy(&x[1], &t->content_key, 8); }     /* the same pixels in a new texture */
        h = CARD_MIX(h, x);
        h = CARD_MIX(h, d->st.ss[i]);
    }
    for (int i = 0; i < o->regs; ++i) h = card_mix(h, i < o->regs_vs ? d->st.vs_f[o->reg[i]] : d->st.ps_f[o->reg[i]], 16);
    return card_mix(h, card_bytes + card_bytes_used, bytes);
}

static uint64_t card_clear_hash(d3d_device *d, uint32_t flags, uint32_t color, float z, uint32_t stencil)
{
    uint64_t h = card_state_hash(d);
    uint32_t x[4] = { flags, flags & 1u ? color : 0, 0, flags & 4u ? stencil : 0 };
    if (flags & 2u) memcpy(&x[2], &z, 4);
    return CARD_MIX(h, x);
}

static card_note *card_note_state(const d3d_device *d, const card_op *o)
{
    card_note *n = &card_notes[card_at];
    memcpy(n->rs, d->st.rs, sizeof n->rs);
    memcpy(n->ss, d->st.ss, sizeof n->ss);
    memcpy(n->tail, (const uint8_t *)&d->st + CARD_TAIL, sizeof n->tail);
    n->regs = n->regs_vs = 0;
    if (o) {
        n->regs = o->regs; n->regs_vs = o->regs_vs;
        for (int i = 0; i < o->regs; ++i) { n->reg_at[i] = o->reg[i]; memcpy(n->reg[i], i < o->regs_vs ? d->st.vs_f[o->reg[i]] : d->st.ps_f[o->reg[i]], 16); }
    }
    n->ds = d->ds;
    return n;
}

static void card_apply_note_state(d3d_device *d, const card_note *n)
{
    memcpy(d->st.rs, n->rs, sizeof n->rs);
    memcpy(d->st.ss, n->ss, sizeof n->ss);
    memcpy((uint8_t *)&d->st + CARD_TAIL, n->tail, sizeof n->tail);
    for (int k = 0; k < n->regs; ++k) memcpy(k < n->regs_vs ? d->st.vs_f[n->reg_at[k]] : d->st.ps_f[n->reg_at[k]], n->reg[k], 16);
}

static void card_owed_real_draw(d3d_device *d, int replay);
static void card_owed_real_clear(d3d_device *d, uint32_t count, const int32_t *rects, uint32_t flags, int replay);

/* The noted operations are drawn after all; from here on the pass is drawn and written down. */
static void card_make(void)
{
    static d3d_state game;
    d3d_device *d = RDEV;
    if (!card_now || card_drawing) return;
    card_drawing = 1;
    d3d_gl_card_held = 0;
    if (!card_at) return;
    d3d_surface *rt[4], *ds = d->ds;
    memcpy(rt, d->rt, sizeof rt);
    memcpy(&game, &d->st, sizeof game);
    card_busy = 1;
    for (int i = 0; i < card_at; ++i) {
        const card_note *n = &card_notes[i];
        card_apply_note_state(d, n);
        ++d3d_constant_generation;
        d->rt[0] = card_target; d->rt[1] = d->rt[2] = d->rt[3] = NULL;
        d->ds = n->ds;
        d->fbo_dirty = 1;
        if (n->clear) {
            card_owed_real_clear(d, 0, NULL, n->flags, 1);
            d3d_gl_clear_rects(d, 0, NULL, n->flags, n->color, n->z, n->stencil);
        } else {
            memset(d->st.streams, 0, sizeof d->st.streams);     /* the vertices are in the note */
            d->st.indices = NULL;
            card_owed_real_draw(d, 1);
            gl_draw_once(d, 4, 0, (uint32_t)n->vertices, (uint32_t)n->vertices / 3u, 0, 0, 0, 0, card_bytes + n->vertex, n->stride,
                (uint32_t)n->vertices * n->stride, NULL, 0);
            ++card_drawn_late;
        }
    }
    card_busy = 0;
    memcpy(&d->st, &game, sizeof game);
    ++d3d_constant_generation;
    memcpy(d->rt, rt, sizeof rt);
    d->ds = ds;
    d->fbo_dirty = 1;
    card_free_kept();
}

static const uint32_t *card_note_view(const card_note *n)
{
    return (const uint32_t *)(const void *)(n->tail + offsetof(d3d_state, viewport) - CARD_TAIL);
}

static int card_view_covers(const uint32_t *a, const uint32_t *b)
{
    int64_t ax = (int32_t)a[0], ay = (int32_t)a[1], bx = (int32_t)b[0], by = (int32_t)b[1];
    int64_t ar = ax + a[2], ab = ay + a[3], br = bx + b[2], bb = by + b[3];
    return a[2] && a[3] && b[2] && b[3] && ax <= bx && ay <= by && ar >= br && ab >= bb;
}

typedef struct { int64_t x1, x2; } card_span;
static int card_i64_cmp(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return x < y ? -1 : x > y;
}
static int card_span_cmp(const void *a, const void *b)
{
    const card_span *x = a, *y = b;
    return x->x1 < y->x1 ? -1 : x->x1 > y->x1 ? 1 : x->x2 > y->x2 ? -1 : x->x2 < y->x2;
}
static int card_rect_empty(card_rect a) { return a.x2 <= a.x1 || a.y2 <= a.y1; }
static int card_rect_covers(card_rect a, card_rect b)
{
    return !card_rect_empty(a) && !card_rect_empty(b) && a.x1 <= b.x1 && a.y1 <= b.y1 && a.x2 >= b.x2 && a.y2 >= b.y2;
}
static card_rect card_rect_intersect(card_rect a, card_rect b)
{
    if (b.x1 > a.x1) a.x1 = b.x1; if (b.y1 > a.y1) a.y1 = b.y1;
    if (b.x2 < a.x2) a.x2 = b.x2; if (b.y2 < a.y2) a.y2 = b.y2;
    return a;
}
static card_rect card_state_area(const uint32_t *view, const uint32_t *scissor, int use_scissor,
    const d3d_surface *rt, const d3d_surface *ds)
{
    if (!rt || !ds) return (card_rect){0};
    card_rect a = { (int32_t)view[0], (int32_t)view[1], (int64_t)(int32_t)view[0] + view[2], (int64_t)(int32_t)view[1] + view[3] };
    uint32_t w = rt->width < ds->width ? rt->width : ds->width, h = rt->height < ds->height ? rt->height : ds->height;
    a = card_rect_intersect(a, (card_rect){0, 0, w, h});
    if (use_scissor) {
        int64_t x = (int32_t)scissor[0], y = (int32_t)scissor[1];
        a = card_rect_intersect(a, (card_rect){ x, y, x + scissor[2], y + scissor[3] });
    }
    return a;
}
static const uint32_t *card_note_scissor(const card_note *n)
{
    return (const uint32_t *)(const void *)(n->tail + offsetof(d3d_state, scissor) - CARD_TAIL);
}
static card_rect card_note_area(const card_note *n, const d3d_surface *rt)
{
    return card_state_area(card_note_view(n), card_note_scissor(n), n->rs[174], rt, n->ds);
}
static card_rect card_draw_area(const d3d_device *d)
{
    return card_state_area(d->st.viewport, d->st.scissor, d->st.rs[174], d->rt[0], d->ds);
}
static card_rect card_clear_area(d3d_device *d, uint32_t count, const int32_t *rects)
{
    card_rect base = card_draw_area(d);
    if (card_rect_empty(base) || !count || !rects) return base;
    card_rect best = {0}; uint64_t best_size = 0;
    for (uint32_t i = 0; i < count; ++i) {
        size_t k = (size_t)i * 4;
        card_rect r = card_rect_intersect(base, (card_rect){ rects[k], rects[k + 1], rects[k + 2], rects[k + 3] });
        if (card_rect_empty(r)) continue;
        uint64_t size = (uint64_t)(r.x2 - r.x1) * (uint64_t)(r.y2 - r.y1);
        if (size > best_size) best = r, best_size = size;
    }
    return best;
}
static int card_clear_covers_area(d3d_device *d, uint32_t count, const int32_t *rects, card_rect target)
{
    card_rect base = card_draw_area(d);
    if (!card_rect_covers(base, target)) return 0;
    if (!count || !rects) return 1;
    if ((size_t)count > (SIZE_MAX / sizeof(int64_t) - 2) / 2 || (size_t)count > SIZE_MAX / sizeof(card_rect)) return 0;
    card_rect *rs = malloc((size_t)count * sizeof *rs);
    int64_t *ys = malloc(((size_t)count * 2 + 2) * sizeof *ys);
    card_span *xs = malloc((size_t)count * sizeof *xs);
    if (!rs || !ys || !xs) { free(rs); free(ys); free(xs); return 0; }
    size_t nr = 0, ny = 0;
    ys[ny++] = target.y1; ys[ny++] = target.y2;
    for (uint32_t i = 0; i < count; ++i) {
        size_t k = (size_t)i * 4;
        card_rect r = card_rect_intersect(base, (card_rect){ rects[k], rects[k + 1], rects[k + 2], rects[k + 3] });
        r = card_rect_intersect(r, target);
        if (card_rect_empty(r)) continue;
        rs[nr++] = r; ys[ny++] = r.y1; ys[ny++] = r.y2;
    }
    qsort(ys, ny, sizeof *ys, card_i64_cmp);
    size_t un = 0;
    for (size_t i = 0; i < ny; ++i) if (!un || ys[i] != ys[un - 1]) ys[un++] = ys[i];
    int covered = nr != 0;
    for (size_t j = 0; covered && j + 1 < un; ++j) {
        size_t nx = 0;
        for (size_t i = 0; i < nr; ++i) if (rs[i].y1 <= ys[j] && rs[i].y2 >= ys[j + 1]) xs[nx++] = (card_span){ rs[i].x1, rs[i].x2 };
        qsort(xs, nx, sizeof *xs, card_span_cmp);
        int64_t at = target.x1;
        for (size_t i = 0; i < nx && at < target.x2; ++i) {
            if (xs[i].x1 > at) break;
            if (xs[i].x2 > at) at = xs[i].x2;
        }
        if (at < target.x2) covered = 0;
    }
    free(rs); free(ys); free(xs);
    return covered;
}

static void card_owed_remove(int i)
{
    --card_owed_count;
    if (i < card_owed_count) memmove(&card_owed_table[i], &card_owed_table[i + 1], (size_t)(card_owed_count - i) * sizeof card_owed_table[0]);
}

static void card_owed_off_draw(d3d_device *d, const card_owed *o, int aspects, card_rect area)
{
    card_off = 1;
    void_log("[cards] frame %u: depth buffer used without a clear, off ds=%p %ux%u rt=%p %ux%u flags=%u z=%g stencil=%u plain=%d aspect=%s draw=%lld,%lld %lldx%lld ok_depth=%lld,%lld %lldx%lld ok_stencil=%lld,%lld %lldx%lld rs7=%u rs14=%u rs23=%u rs52=%u",
        d->frame, (const void *)o->ds, o->ds ? o->ds->width : 0, o->ds ? o->ds->height : 0, (void *)o->rt,
        o->rt ? o->rt->width : 0, o->rt ? o->rt->height : 0, o->clear.flags & 6u, (double)o->clear.z, o->clear.stencil, o->plain,
        aspects == 6 ? "depth+stencil" : aspects == 2 ? "depth" : "stencil",
        (long long)area.x1, (long long)area.y1, (long long)(area.x2 - area.x1), (long long)(area.y2 - area.y1),
        (long long)o->ok[0].x1, (long long)o->ok[0].y1, (long long)(o->ok[0].x2 - o->ok[0].x1), (long long)(o->ok[0].y2 - o->ok[0].y1),
        (long long)o->ok[1].x1, (long long)o->ok[1].y1, (long long)(o->ok[1].x2 - o->ok[1].x1), (long long)(o->ok[1].y2 - o->ok[1].y1),
        d->st.rs[7], d->st.rs[14], d->st.rs[23], d->st.rs[52]);
    card_owed_count = 0;
}

static void card_owed_table_full(d3d_device *d, const d3d_surface *ds, uint32_t flags)
{
    card_off = 1;
    void_log("[cards] frame %u: depth-clear table full, off ds=%p %ux%u flags=%u", d->frame, (const void *)ds,
        ds ? ds->width : 0, ds ? ds->height : 0, flags & 6u);
    card_owed_count = 0;
}

static void card_owed_nonplain(card_owed *o, const card_note *cause, const char *why)
{
    o->plain = 0;
    if (o->nonplain_logged) return;
    o->nonplain_logged = 1;
    if (card_nonplain_logged++ >= 6) return;
    d3d_surface *rt = card_target;
    void_log("[cards] non-plain frame %u rt=%ux%u ds=%ux%u cause=%s rs7=%u rs14=%u rs23=%u rs52=%u",
        RDEV->frame, rt ? rt->width : 0, rt ? rt->height : 0, o->ds ? o->ds->width : 0, o->ds ? o->ds->height : 0,
        why, cause->rs[7], cause->rs[14], cause->rs[23], cause->rs[52]);
}

static void card_owed_pay(d3d_device *d, int i)
{
    static d3d_state game;
    d3d_surface *rt[4], *ds = d->ds;
    card_owed *o = &card_owed_table[i];
    uint32_t rs7 = d->st.rs[7], rs14 = d->st.rs[14], rs23 = d->st.rs[23], rs52 = d->st.rs[52];
    int busy = card_busy;
    memcpy(rt, d->rt, sizeof rt);
    memcpy(&game, &d->st, sizeof game);
    card_busy = 1;
    card_apply_note_state(d, &o->clear);
    d->rt[0] = o->rt ? o->rt : rt[0]; d->rt[1] = d->rt[2] = d->rt[3] = NULL;
    d->ds = (d3d_surface *)o->ds;
    ++d3d_constant_generation;
    d->fbo_dirty = 1;
    d3d_gl_clear_rects(d, 0, NULL, o->clear.flags & 6u, 0, o->clear.z, o->clear.stencil);
    card_busy = busy;
    memcpy(&d->st, &game, sizeof game);
    ++d3d_constant_generation;
    memcpy(d->rt, rt, sizeof rt);
    d->ds = ds;
    d->fbo_dirty = 1;
    ++card_paid;
    if (card_paid <= 6 || card_paid % 100000 == 0)
        void_log("[cards] paid clear %llu frame %u rt=%ux%u ds=%ux%u flags=%u z=%g rs7=%u rs14=%u rs23=%u rs52=%u",
            (unsigned long long)card_paid, d->frame, o->rt ? o->rt->width : rt[0] ? rt[0]->width : 0,
            o->rt ? o->rt->height : rt[0] ? rt[0]->height : 0, o->ds ? o->ds->width : 0, o->ds ? o->ds->height : 0,
            o->clear.flags & 6u, (double)o->clear.z, rs7, rs14, rs23, rs52);
}

static int card_owed_all_ok(const card_owed *o)
{
    uint32_t flags = o->clear.flags & 6u;
    return (! (flags & 2u) || card_rect_covers(o->ok[0], o->area)) &&
        (!(flags & 4u) || card_rect_covers(o->ok[1], o->area));
}

static void card_owed_replace(card_owed *o, const card_note *n)
{
    o->clear = *n; o->rt = card_target; o->area = card_note_area(n, card_target);
    memset(o->ok, 0, sizeof o->ok);
    o->plain = 1; o->nonplain_logged = 0;
}

static void card_owed_real_draw(d3d_device *d, int replay)
{
    if (!card_owed_count || (card_busy && !replay) || !(d->st.rs[7] || d->st.rs[52])) return;
    card_rect area = card_draw_area(d);
    if (card_rect_empty(area)) return;
    int aspects = (d->st.rs[7] ? 2 : 0) | (d->st.rs[52] ? 4 : 0);
    for (int i = 0; i < card_owed_count; ++i) if (d->ds == card_owed_table[i].ds) {
        card_owed *o = &card_owed_table[i];
        int missing = ((aspects & 2) && !card_rect_covers(o->ok[0], area) ? 2 : 0) |
            ((aspects & 4) && !card_rect_covers(o->ok[1], area) ? 4 : 0);
        if (!missing) return;
        if (o->plain) { card_owed_pay(d, i); card_owed_remove(i); }
        else card_owed_off_draw(d, o, missing, area);
        return;
    }
}

static void card_owed_real_clear(d3d_device *d, uint32_t count, const int32_t *rects, uint32_t flags, int replay)
{
    if (!card_owed_count || (card_busy && !replay) || !(flags & 6u)) return;
    for (int i = 0; i < card_owed_count; ++i) if (d->ds == card_owed_table[i].ds) {
        card_owed *o = &card_owed_table[i];
        if ((flags & (o->clear.flags & 6u)) == (o->clear.flags & 6u) && card_clear_covers_area(d, count, rects, o->area)) {
            card_owed_remove(i); return;
        }
        if (o->plain) { card_owed_pay(d, i); card_owed_remove(i); return; }
        card_rect area = card_clear_area(d, count, rects);
        if (card_rect_empty(area)) return;
        if ((flags & 2u) && !card_rect_covers(o->ok[0], area)) o->ok[0] = area;
        if ((flags & 4u) && !card_rect_covers(o->ok[1], area)) o->ok[1] = area;
        if (card_owed_all_ok(o)) card_owed_remove(i);
        return;
    }
}

static void card_owed_written(card_owed *o, const card_note *n)
{
    if (n->rs[7] && n->rs[14]) memset(&o->ok[0], 0, sizeof o->ok[0]);
    if (n->rs[52]) memset(&o->ok[1], 0, sizeof o->ok[1]);
    if ((n->rs[7] && n->rs[14]) || n->rs[52]) card_owed_nonplain(o, n, "draw");
}

static void card_owed_end(void)
{
    for (int i = 0; i < card_at; ++i) {
        card_note *n = &card_notes[i];
        if (!n->clear || !n->ds || !(n->flags & 6u)) continue;
        int k;
        for (k = 0; k < card_owed_count && card_owed_table[k].ds != n->ds; ++k) {}
        if (k == card_owed_count) {
            if (card_owed_count == 4) {
                card_owed_nonplain(&card_owed_table[0], n, "table-full");
                card_owed_table_full(RDEV, n->ds, n->flags);
                return;
            }
            card_owed_table[k] = (card_owed){ .ds = n->ds, .clear = *n, .rt = card_target,
                .area = card_note_area(n, card_target), .plain = 1 };
            ++card_owed_count;
            continue;
        }
        card_owed *o = &card_owed_table[k];
        const uint32_t *oldv = card_note_view(&o->clear), *newv = card_note_view(n);
        uint32_t oldflags = o->clear.flags & 6u, newflags = n->flags & 6u;
        int same = oldflags == newflags && o->clear.stencil == n->stencil && !memcmp(&o->clear.z, &n->z, sizeof n->z);
        int old_covers = card_view_covers(oldv, newv), new_covers = card_view_covers(newv, oldv);
        card_rect newarea = card_note_area(n, card_target);
        int replaces_nonplain = !o->plain && (newflags & oldflags) == oldflags && new_covers && card_rect_covers(newarea, o->area);
        memset(o->ok, 0, sizeof o->ok);
        if (replaces_nonplain || (same && new_covers && !old_covers) || (!same && new_covers)) card_owed_replace(o, n);
        else if (!same || !old_covers) card_owed_nonplain(o, n, "clear-merge");
    }
    for (int i = 0; i < card_at; ++i) {
        card_note *n = &card_notes[i];
        if (!n->clear && n->ds) for (int k = 0; k < card_owed_count; ++k)
            if (card_owed_table[k].ds == n->ds) card_owed_written(&card_owed_table[k], n);
    }
}

/* Something else than the pass at hand follows. */
static void card_end(void)
{
    if (!card_now || card_busy) return;
    card *c = card_now;
    if (!card_drawing && card_at == c->count) {
        card_owed_end();
        c->misses = 0;
        c->nap = 0;
        if (++card_left == 1 || card_left == 100000)
            void_log("[cards] frame %u: %llu passes left out, %llu looked at, %llu operations drawn late", RDEV->frame, (unsigned long long)card_left,
                (unsigned long long)card_seen, (unsigned long long)card_drawn_late);
    } else {
        if (!card_drawing) card_make();       /* shorter than the last time */
        c->count = card_at;
        c->valid = card_at > 0 && card_at <= CARD_OPS && c->valid != 2;
        c->gl = card_target->container->gl;
        if (++c->misses >= 4) {
            c->nap = c->nap ? c->nap < 64 ? c->nap * 2 : 64 : 8;
            c->sleep_until = RDEV->frame + c->nap;
            c->misses = c->valid = 0;
        }
    }
    card_now = NULL;
    d3d_gl_card_held = 0;
    card_free_kept();
}

static void card_begin(d3d_device *d)
{
    const d3d_surface *s = d->rt[0];
    card *c = NULL, *empty = NULL;
    for (int i = 0; i < CARD_SLOTS && !c; ++i) if (cards[i].s == s) c = &cards[i]; else if (!cards[i].s && !empty) empty = &cards[i];
    if (!c) {
        if (!(c = empty)) return;
        card_op *op = c->op ? c->op : (card_op *)calloc(CARD_OPS, sizeof *op);
        if (!op || (!card_notes && !(card_notes = (card_note *)malloc(CARD_OPS * sizeof *card_notes)))) return;
        *c = (card){ .s = s, .op = op };
    }
    if ((int32_t)(d->frame - c->sleep_until) < 0 && c->sleep_until) return;
    ++card_seen;
    card_now = c;
    card_target = d->rt[0];
    card_at = card_cleared = 0;
    card_bytes_used = 0;
    card_drawing = !(c->valid == 1 && c->gl == s->container->gl);
    if (card_drawing) c->valid = 1;
    d3d_gl_card_held = !card_drawing;
}

/* 1: the clear is noted and not made. */
static int card_clear(d3d_device *d, uint32_t count, const int32_t *rects, uint32_t flags, uint32_t color, float z, uint32_t stencil)
{
    if (!d3d_rt_threaded() || card_busy || gles_cards <= 0 || card_off) return 0;
    if (card_now && d->rt[0] != card_target) card_end();
    int whole = !count && covers_target(d, d->rt[0]);
    if (!card_now && (flags & 1u) && whole && card_target_of(d)) card_begin(d);
    int left = 0;
    if (card_now && card_now->valid != 2) {
        card_cleared |= (int)flags;
        card_op *o = &card_now->op[card_at < CARD_OPS ? card_at : 0];
        uint64_t h = card_clear_hash(d, flags, color, z, stencil);
        if (!whole || card_at >= CARD_OPS || !card_target_of(d)) { card_make(); card_now->valid = 2; }
        else if (!card_drawing && card_at < card_now->count && !o->ps && o->hash == h) {
            card_note *n = card_note_state(d, NULL);
            n->clear = 1; n->flags = flags; n->color = color; n->z = z; n->stencil = stencil;
            ++card_at;
            left = 1;
        } else {
            card_make();
            o->hash = h; o->vs = o->ps = NULL; o->regs = 0;
            ++card_at;
        }
    }
    if (!left) card_owed_real_clear(d, count, rects, flags, 0);
    return left;
}

typedef struct { int follow; uint32_t stride; size_t bytes; } card_step;
/* Before a draw. 1: it is noted and not made. */
static int card_draw(d3d_device *d, card_step *step, const card_call *a)
{
    step->follow = 0;
    if (card_busy || gles_cards <= 0 || card_off) return 0;
    if (card_now && d->rt[0] != card_target) card_end();
    if (!card_now || card_drawing) { if (!card_now || card_now->valid == 2) return 0; }
    const d3d_shader *vs = (const d3d_shader *)d->st.vs, *ps = (const d3d_shader *)d->st.ps;
    int depth = (d->st.rs[7] ? 2 : 0) | (d->st.rs[52] ? 4 : 0);      /* what it reads must have been cleared in this pass */
    int fits = card_at < CARD_OPS && !(depth & ~card_cleared) && vs && ps && !d3d_gl_query_open && card_target_of(d);
    uint32_t stride = fits ? card_vertices(d, a) : 0;
    if (!stride) fits = 0;
    if (fits) for (int i = 0; i < 16; ++i) if (d->st.textures[i] == (void *)card_target->container && srgb_pixel_samplers(d) >> i & 1u) fits = 0;
    if (!fits) { card_make(); card_now->valid = 2; return 0; }
    size_t bytes = (size_t)a->vertex_count * stride;
    const card_op *o = &card_now->op[card_at];
    if (!card_drawing && card_at < card_now->count && o->vs == vs && o->ps == ps && o->hash == card_draw_hash(d, o, stride, bytes)) {
        card_note *n = card_note_state(d, o);
        n->clear = 0; n->vertices = (int)a->vertex_count; n->stride = stride; n->vertex = card_bytes_used;
        card_bytes_used += (bytes + 15u) & ~(size_t)15;
        ++card_at;
        return 1;
    }
    if (!card_drawing) {
        size_t held = card_bytes_used;       /* the vertices of this draw lie behind the noted ones */
        card_bytes_used += bytes;
        card_make();
        card_bytes_used = held;
    }
    step->follow = 1;
    step->bytes = bytes;
    step->stride = stride;
    return 0;
}

/* After a draw that was made: its program is known now. */
static void card_drew(d3d_device *d, const card_step *step)
{
    if (!step->follow || !card_now || card_now->valid == 2) return;
    card_op *o = &card_now->op[card_at];
    int vertex = 0, n = d3d_shader_constants_read(o->reg, CARD_REGS, &vertex);
    if (n < 0) { card_now->valid = 2; return; }
    o->regs = (uint16_t)n; o->regs_vs = (uint16_t)vertex;
    o->vs = d->st.vs; o->ps = d->st.ps;
    o->hash = card_draw_hash(d, o, step->stride, step->bytes);
    ++card_at;
}

/* Before a record that is not known to leave the noted operations alone (d3d9_thread.c). */
int d3d_gl_card_waits(void (*fn)(void *));
void d3d_gl_card_settle(void (*fn)(void *))
{
    (void)fn;
    if (card_now && !card_drawing && card_at == card_now->count) card_end();
    else card_make();
}

static void card_present(void)
{
    if (gles_cards < 0) {
        const char *text = getenv("SS_GLES_CARDS");
        gles_cards = text && *text ? atoi(text) != 0 : CARDS_DEFAULT;
        void_log("[cards] option %d", gles_cards);
    }
    card_end();
}

/* A surface is written by the GPU. */
static void card_surface_written(const d3d_surface *s)
{
    if (!s || !s->container) return;
    card_texture_written(s->container->gl);
    if (s->format != 21) return;
    for (int i = 0; i < CARD_SLOTS; ++i) if (cards[i].s && cards[i].s->container == s->container && &cards[i] != card_now) cards[i].valid = 0;
}

/* A surface goes, while draws may be noted. */
void d3d_gl_card_forget_surface(const d3d_surface *s)
{
    if (d3d_gl_card_held && !card_busy) for (int i = 0; i < card_at; ++i) if (card_notes[i].ds == s) { card_make(); break; }
    for (int i = 0; i < CARD_SLOTS; ++i) if (cards[i].s == s) {
        if (card_now == &cards[i]) { card_make(); card_now = NULL; }
        cards[i].s = NULL; cards[i].valid = 0;
    }
    for (int i = 0; i < card_owed_count; ) {
        if (card_owed_table[i].ds == s) card_owed_remove(i);
        else { if (card_owed_table[i].rt == s) card_owed_table[i].rt = NULL; ++i; }
    }
}

static int gl_draw_card(d3d_device *d, uint32_t primitive, uint32_t start_vertex, uint32_t vertex_count, uint32_t prim_count, int indexed,
    uint32_t base_vertex, uint32_t start_index, uint32_t min_index, const void *up_vertices, uint32_t up_stride, uint32_t up_vertex_bytes,
    const void *up_indices, int up_index32)
{
    if (lamp_black(d)) return 1;
    card_step step;
    card_call call = { primitive, start_vertex, vertex_count, base_vertex, start_index, up_stride, indexed, up_index32, up_vertices, up_indices };
    if (card_draw(d, &step, &call)) return 1;
    card_owed_real_draw(d, 0);
    int drawn = gl_draw_once(d, primitive, start_vertex, vertex_count, prim_count, indexed, base_vertex, start_index, min_index,
        up_vertices, up_stride, up_vertex_bytes, up_indices, up_index32);
    if (drawn) card_drew(d, &step);
    return drawn;
}
