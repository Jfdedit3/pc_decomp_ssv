/* One precise counter per draw. Overlapping D3D queries reference the same
 * counters, avoiding illegal nesting of Vulkan occlusion queries. */
#define OCC_SLOTS 256
typedef struct occ_chunk {
    struct occ_chunk *next;
    VkQueryPool pool;
    uint32_t used;
} occ_chunk;
typedef struct occ_span {
    struct occ_span *next;
    occ_chunk *chunk;
    uint32_t first, count;
} occ_span;
typedef struct occ_query {
    struct occ_query *next;
    d3d_query *q;
    occ_span *spans;
    int active, ended;
} occ_query;
static occ_chunk *occ_chunks, *occ_current;
static occ_query *occ_queries;
static int occ_drawing;

static int occlusion_active(void)
{
    for (occ_query *q = occ_queries; q; q = q->next) if (q->active) return 1;
    return 0;
}
static void occ_reap(void)
{
    occ_chunk **at = &occ_chunks;
    while (*at) {
        occ_chunk *chunk = *at;
        int held = chunk == occ_current;
        for (occ_query *q = occ_queries; !held && q; q = q->next)
            for (occ_span *s = q->spans; s; s = s->next) if (s->chunk == chunk) held = 1;
        if (held) { at = &chunk->next; continue; }
        retire_t *retire = retire_alloc();
        if (!retire) { at = &chunk->next; continue; }
        retire->query_pool = chunk->pool;
        *at = chunk->next;
        free(chunk);
    }
}
static void occ_clear(occ_query *q)
{
    while (q->spans) { occ_span *s = q->spans; q->spans = s->next; free(s); }
    q->active = q->ended = 0;
    occ_reap();
}
static int occlusion_prepare(void)
{
    if (!occlusion_active() || (occ_current && occ_current->used < OCC_SLOTS)) return 1;
    end_pass();
    if (!ensure_cb()) return 0;
    occ_chunk *chunk = calloc(1, sizeof *chunk);
    if (!chunk) void_fatal("Occlusion query allocation failed");
    VkQueryPoolCreateInfo info = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType = VK_QUERY_TYPE_OCCLUSION, .queryCount = OCC_SLOTS };
    if (V.vkCreateQueryPool(device, &info, NULL, &chunk->pool) != VK_SUCCESS)
        void_fatal("Vulkan occlusion pool allocation failed");
    V.vkCmdResetQueryPool(cur_cb, chunk->pool, 0, OCC_SLOTS);
    cb_used = 1;
    chunk->next = occ_chunks; occ_chunks = chunk; occ_current = chunk;
    occ_reap();
    return 1;
}
static void occlusion_draw_begin(void)
{
    occ_drawing = occlusion_active();
    if (!occ_drawing) return;
    uint32_t index = occ_current->used++;
    for (occ_query *q = occ_queries; q; q = q->next) if (q->active) {
        occ_span *s = q->spans;
        if (!s || s->chunk != occ_current || s->first + s->count != index) {
            s = calloc(1, sizeof *s);
            if (!s) void_fatal("Occlusion span allocation failed");
            s->chunk = occ_current; s->first = index; s->next = q->spans; q->spans = s;
        }
        ++s->count;
    }
    V.vkCmdBeginQuery(cur_cb, occ_current->pool, index, VK_QUERY_CONTROL_PRECISE_BIT);
}
static void occlusion_draw_end(void)
{
    if (occ_drawing) V.vkCmdEndQuery(cur_cb, occ_current->pool, occ_current->used - 1);
    occ_drawing = 0;
}
void cdr_vk_occlusion_issue(d3d_query *query, uint32_t flags)
{
    ++up_epoch;
    occ_query *q = occ_queries;
    while (q && q->q != query) q = q->next;
    if (!q) {
        q = calloc(1, sizeof *q);
        if (!q) void_fatal("Occlusion query allocation failed");
        q->q = query; q->next = occ_queries; occ_queries = q;
    }
    if (flags & 2) { occ_clear(q); q->active = 1; }
    if (flags & 1) { q->active = 0; q->ended = 1; }
}
int cdr_vk_occlusion_result(d3d_query *query, uint32_t *samples)
{
    occ_query *q = occ_queries;
    while (q && q->q != query) q = q->next;
    if (!q || !q->ended) return 0;
    uint64_t total = 0, results[OCC_SLOTS][2];
    for (occ_span *s = q->spans; s; s = s->next) {
        VkResult result = V.vkGetQueryPoolResults(device, s->chunk->pool, s->first, s->count,
            sizeof results, results, sizeof results[0], VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (result == VK_NOT_READY) return 0;
        if (result != VK_SUCCESS) { lost_if(result, "occlusion result"); return 0; }
        for (uint32_t i = 0; i < s->count; ++i) {
            if (!results[i][1]) return 0;
            if (total < UINT32_MAX) total += results[i][0] > UINT32_MAX - total ? UINT32_MAX - total : results[i][0];
        }
    }
    *samples = total > UINT32_MAX ? UINT32_MAX : (uint32_t)total;
    return 1;
}
void cdr_vk_query_destroy(d3d_query *query)
{
    occ_query **at = &occ_queries;
    while (*at && (*at)->q != query) at = &(*at)->next;
    if (*at) { occ_query *q = *at; occ_clear(q); *at = q->next; free(q); occ_reap(); }
    for (unsigned i = 0; i < 64; ++i) if (qside[i].q == query) memset(&qside[i], 0, sizeof qside[i]);
}
static void occlusion_shutdown(void)
{
    if (!device) return;
    while (occ_queries) { occ_query *q = occ_queries; occ_queries = q->next;
        while (q->spans) { occ_span *s = q->spans; q->spans = s->next; free(s); } free(q); }
    while (occ_chunks) { occ_chunk *c = occ_chunks; occ_chunks = c->next;
        V.vkDestroyQueryPool(device, c->pool, NULL); free(c); }
    occ_current = NULL; occ_drawing = 0;
}
