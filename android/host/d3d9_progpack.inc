/* Programs ahead of their first draw. Included by d3d9_shader.c.
 *
 * A program missing from the binary cache stops the render thread for 100 to
 * 250 ms on a Mali-G76, and a race meets new ones all the time (crashes, power
 * plays, rain). program_pack.bin (tools/program_pack/generate.py) lists programs
 * the game is known to draw with: the final GLSL of both stages, the attribute
 * bindings, and the state bits the program is chosen by. Two steps use it:
 *
 * 1. pack_main, low-priority threads with GL contexts of their own (nothing is
 *    shared, so no lock of the render thread's context is involved), builds
 *    what the binary cache of this driver lacks and stores the binaries.
 *    Programs whose two shaders the game has created go first; in a race only
 *    those are built, the rest waits for the menus.
 * 2. d3d_progpack_pump, on the render thread after each present, loads a
 *    program from the cache as soon as both its shaders exist, a few
 *    milliseconds a frame, so that no draw has to. Records of group 2 are
 *    guesses at the sampler states: they are built, and loaded when drawn with.
 *
 * The texts of the pack decode every sRGB read in the shader (Mali-G76). A driver
 * that reads some textures in hardware (Adreno) draws with variants that decode
 * fewer samplers, and which ones depends on the textures of the draw: pack_open
 * lists every such variant of a record, its text is derived from the record's.
 * Three programs of the port itself, the lighting shader for gles-light and the
 * shaders without their fade for gles-fade are listed too.
 *
 * The pack never decides what is drawn: a program is found by its exact GLSL
 * (program_key), so a stale record costs time and changes nothing. */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <zlib.h>

int d3d_gl_gles_minor(void);               /* d3d9_gl.c */
int d3d_gl_srgb_reads(void);               /* SRGB_READS_*, d3d9_gl.c */
char *d3d_gl_srgb_plain(const char *text); /* d3d9_srgb.inc */
int d3d_gl_port_texts(unsigned i, const char **vs, const char **ps);   /* d3d9_glpost.inc */
unsigned port_fps_race_frames(void);       /* fps_unlock.c */
uint64_t void_audio_pause_state(void);     /* android_main.c, main.c: bit 0 = paused */

#define PACK_MAGIC 0x50505353u             /* "SSPP" */
#define PACK_VERSION 1u
#define PACK_NONE UINT32_MAX
#define PACK_LATER (UINT32_MAX - 1u)
#define PACK_THREADS 3
#define PACK_FREE_SPACE (256ull << 20)     /* the whole pack takes about 45 MB; the game's saves are on the same partition */
#define PACK_LIGHT_PS UINT64_C(0x897a51426ffd5174)   /* the deferred lighting, E2A98E94 in d3d9_gllight.inc */
#define PACK_LIGHT_MENU_PS UINT64_C(0xc589b77a274ecd1e)   /* the same of the front end, ABB5073E */
#define PACK_LIGHT_KEY (1u << 30)
#define PACK_LIGHT_EARLY_KEY (1u << 28)     /* .. and without its depth write */
#define PACK_SUN_KEY (1u << 26)            /* .. without needless look-ups into the shadow map */
#define PACK_BLUR_PS UINT64_C(0x0e28385fe42c6350)    /* the motion blur, 51940210 in d3d9_gl.c */
#define PACK_BLUR_KEY (1u << 27)           /* .. that finds its matrix by number, d3d9_glblur.inc */
#define PACK_FADE_KEY (1u << 29)           /* the pair without the discard of its fade, d3d9_glfade.inc */
enum { SRGB_READS_LEGACY, SRGB_READS_SHADER, SRGB_READS_MIXED, SRGB_READS_HARDWARE };   /* as in d3d9_gl.c */

typedef struct {
    uint64_t vs_key, ps_key;               /* bytecode of the two shaders; 0: a generated fixed-function half */
    uint32_t vs_text, ps_text, names;      /* text numbers; names: one attribute name per line */
    uint32_t mask, srgb_key;
    int32_t alpha_mode;
    uint32_t attr_count;
    uint8_t usage[16], index[16];
    uint32_t group;                        /* 0: seen in a run, 1: predicted, 2: predicted, one of several variants */
} pack_record;
_Static_assert(sizeof(pack_record) == 80, "pack record layout");

enum { PACK_MISSING, PACK_BUILDING, PACK_STORED, PACK_FAILED };
typedef struct {
    uint64_t key[2];
    _Atomic int state, live;
    uint32_t vs_sid, ps_sid;
    uint32_t text_key;                     /* srgb_key of the pack's text; the record's own may differ */
    uint8_t port;                          /* n: program n - 1 of d3d_gl_port_texts, not of the pack */
    uint8_t late;                          /* one of the variants of a pair: loaded when drawn with */
    uint8_t waiting;                       /* render thread: in pack_waiting */
} pack_item;

__asm__(".section .rodata.program_pack,\"a\",%progbits\n.balign 8\nprogram_pack_begin:\n.incbin \"program_pack.bin\"\n"
        "program_pack_end:\n.balign 8\n.previous\n");
extern const uint8_t program_pack_begin[] __attribute__((visibility("hidden")));
extern const uint8_t program_pack_end[] __attribute__((visibility("hidden")));

static uint8_t *pack_raw;                  /* the inflated pack; freed when nothing is left to build */
static const uint32_t *pack_text_at;
static const char *pack_texts;
static pack_record *pack_records;
static pack_item *pack_items;
static uint32_t pack_count;
static uint64_t *pack_sid_key;             /* sorted bytecode keys of the records */
static d3d_shader **pack_sid_shader;       /* render thread: the live shader with that key */
static uint32_t *pack_sid_first, *pack_sid_records, pack_sids;
static _Atomic int pack_ready;
static pthread_mutex_t pack_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint32_t pack_built, pack_failed;
static _Atomic int pack_stop;              /* a binary could not be stored: compiling more is for nothing */

static int pack_reads;                     /* d3d_gl_srgb_reads, set before the thread starts */
static int pack_g76;                       /* the GPU that has gles-light-list, -sun and -swap on (light_default), the same */

/* Explicit QA trials leave the renderer-family safety policy unchanged. */
static int pack_test_workers, pack_test_entry = -1;
static _Atomic unsigned pack_link_serial, pack_links_active;
static _Atomic uint32_t pack_link_ring[16][3]; /* entry, thread, active */

static const char *pack_text(uint32_t n) { return pack_texts + pack_text_at[n]; }

/* The final texts of one item; *made is to be freed after use. */
static void pack_item_texts(uint32_t at, const char **vs, const char **ps, char **made)
{
    const pack_record *r = &pack_records[at];
    const pack_item *item = &pack_items[at];
    *made = NULL;
    if (item->port) { d3d_gl_port_texts(item->port - 1u, vs, ps); return; }
    *vs = pack_text(r->vs_text);
    *ps = pack_text(r->ps_text);
    if (item->text_key == r->srgb_key) return;
    char *plain = item->text_key ? d3d_gl_srgb_plain(*ps) : NULL;
    *made = d3d_gl_srgb_source(plain ? plain : *ps, r->srgb_key);
    free(plain);
    *ps = *made;
}

/* The text of a record can be taken back to the game's shader and made again: only then its variants are listed. */
static int pack_reversible(const pack_record *r)
{
    const char *text = pack_text(r->ps_text);
    char *plain = d3d_gl_srgb_plain(text), *again = plain ? d3d_gl_srgb_source(plain, r->srgb_key) : NULL;
    int same = again && !strcmp(again, text);
    free(again);
    free(plain);
    return same;
}

/* Shaders that read the depth buffer of the pass they draw in, by the sampler: lamps s3, soft particles s12 and s13. Their
 * variants for option gles-light-swap, key bits 24 and 25 (d3d9_glswap.inc). */
static const uint64_t pack_depth_s3[] = { UINT64_C(0x8cab0bc45997324f), UINT64_C(0x5f0f650db164da8d), UINT64_C(0x4677fac6d532d2a1), UINT64_C(0x8d53b32b4317cf64),
        UINT64_C(0xb0465d120c27b9a8), UINT64_C(0x7507cef18fc147bb) },
    pack_depth_s12[] = { UINT64_C(0x2e7cd94a5c3201c8), UINT64_C(0x056af354a37795bc), UINT64_C(0xc38cb18628e3a71b), UINT64_C(0x2ad3a0bb505d656b),
        UINT64_C(0x9dd886a88dad7ffb), UINT64_C(0x54dd10ce284112a3), UINT64_C(0xb9e988f8f737c921), UINT64_C(0xa391fa7f02299e68), UINT64_C(0x2e2bf68256aabb60),
        UINT64_C(0xd9a4467c7a9fe19f), UINT64_C(0x5b778919fc9d6a1a), UINT64_C(0x42c909e4d25b6222), UINT64_C(0xf4c1ed8d59f5b72b),
        UINT64_C(0x510fb4ff3f9872f4), UINT64_C(0xdfc9ce6c3137db9f), UINT64_C(0x604d1f258144c104), UINT64_C(0xc77bc2e1783b3508) },
    pack_depth_s13[] = { UINT64_C(0x2ba9babf6ede1fa9), UINT64_C(0x908e1479bb4d5ffc), UINT64_C(0x64113abaeda644b9), UINT64_C(0x48821d6bb7ab5460),
        UINT64_C(0xe3c77cc682f93c0a), UINT64_C(0xe0ea3a41f13f32f0), UINT64_C(0x99fb243439462b4b) };
static uint32_t pack_depth_key(const pack_record *r)
{
    if (!pack_g76) return 0;
    for (unsigned i = 0; i < sizeof pack_depth_s3 / 8; ++i) if (pack_depth_s3[i] == r->ps_key) return 1u << 24;
    for (unsigned i = 0; i < sizeof pack_depth_s12 / 8; ++i) if (pack_depth_s12[i] == r->ps_key) return 2u << 24;
    for (unsigned i = 0; i < sizeof pack_depth_s13 / 8; ++i) if (pack_depth_s13[i] == r->ps_key) return 3u << 24;
    return 0;
}

/* The other lighting shaders, light_sun_shaders and light_shaders in d3d9_gl.c. */
static const uint64_t pack_light_sun[] = {
    UINT64_C(0x4421132ec2368e3c), UINT64_C(0x8a1b025885e4c416), UINT64_C(0x9f2d3068d0515c14), UINT64_C(0x663916ca170eff99),
    UINT64_C(0x333f37c83db9be95), UINT64_C(0x078f38609dba602e), UINT64_C(0x013274133f6bd637), UINT64_C(0xc4b222bfe2bdd8ce),
    UINT64_C(0x6fc1fc8290343aac), UINT64_C(0xdbc3546926a28123), UINT64_C(0xc8030c712bdf2e5d), UINT64_C(0x2b734d79dbed11aa) };
static const uint64_t pack_light[] = {
    UINT64_C(0x014b6b3237befdbe), UINT64_C(0xd741d6ed19c5c0f3), UINT64_C(0x97b546e3e61acf72), UINT64_C(0x862c525a9f3419d4),
    UINT64_C(0xd5f10282cd1be959), UINT64_C(0x6f31e0d8bb964e85), UINT64_C(0xc9531ccf6c752a75), UINT64_C(0x5686ac2f9c8f6475),
    UINT64_C(0xe573779b2b47ca55) };
static int pack_light_kind(uint64_t ps)
{
    for (unsigned i = 0; i < sizeof pack_light_sun / 8; ++i) if (pack_light_sun[i] == ps) return 2;
    for (unsigned i = 0; i < sizeof pack_light / 8; ++i) if (pack_light[i] == ps) return 1;
    return 0;
}

static uint32_t pack_add(uint32_t n, const pack_record *r, uint32_t key, int late)
{
    pack_records[n] = *r;
    pack_records[n].srgb_key = key;
    pack_items[n].text_key = r->srgb_key;
    pack_items[n].late = (uint8_t)late;
    return n + 1;
}

/* Fills pack_records and pack_items; returns how many there are. */
static uint32_t pack_list(const pack_record *from, uint32_t count)
{
    uint32_t room = count, n = 0, port = 0;
    const char *vs, *ps;
    while (d3d_gl_port_texts(port, &vs, &ps)) ++port;
    room += port + 3u * count;
    for (uint32_t i = 0; i < count; ++i) room += (pack_depth_key(&from[i]) ? 2u : 1u) * (1u << __builtin_popcount(from[i].srgb_key & 0xffffu)) + 1u;
    room *= 9u; /* picture variants of every sRGB read combination */
    pack_records = (pack_record *)calloc(room, sizeof *pack_records);
    pack_items = (pack_item *)calloc(room, sizeof *pack_items);
    uint8_t *listed = (uint8_t *)calloc(count, 1);
    if (!pack_records || !pack_items || !listed) void_fatal("program pack: out of memory");
    for (; n < port; ++n) pack_items[n].port = (uint8_t)(n + 1u);
    for (uint32_t i = 0; i < count; ++i) {
        const pack_record *r = &from[i];
        if (r->srgb_key & ((1u << 20) | (1u << 21) | (1u << 23))) {
            if (pack_reads == SRGB_READS_SHADER) n = pack_add(n, r, r->srgb_key, 0);
            continue; /* Hardware read combinations are derived from the base records below. */
        }
        uint32_t reads = r->srgb_key & 0xffffu, high = r->srgb_key & ~0xffffu, left = pack_depth_key(r);
        if (r->ps_key == PACK_LIGHT_PS || r->ps_key == PACK_LIGHT_MENU_PS) {
            n = pack_add(n, r, r->srgb_key | PACK_LIGHT_KEY, pack_reads != SRGB_READS_SHADER);
            n = pack_add(n, r, r->srgb_key | PACK_LIGHT_KEY | PACK_LIGHT_EARLY_KEY, pack_reads != SRGB_READS_SHADER);
            if (pack_g76) n = pack_add(n, r, r->srgb_key | PACK_LIGHT_EARLY_KEY, pack_reads != SRGB_READS_SHADER);      /* gles-light-swap */
        }
        int light = pack_g76 ? pack_light_kind(r->ps_key) : 0;
        if (light) {
            uint32_t key = r->srgb_key | PACK_LIGHT_EARLY_KEY | (light == 2 ? PACK_SUN_KEY : 0);
            n = pack_add(n, r, key, pack_reads != SRGB_READS_SHADER);
            n = pack_add(n, r, key | PACK_LIGHT_KEY, pack_reads != SRGB_READS_SHADER);      /* with a depth copy */
            if (light == 2) n = pack_add(n, r, r->srgb_key | PACK_SUN_KEY, pack_reads != SRGB_READS_SHADER);      /* light_quad said no: split screen */
        }
        if (r->ps_key == PACK_BLUR_PS) n = pack_add(n, r, r->srgb_key | PACK_BLUR_KEY, pack_reads != SRGB_READS_SHADER);
        if (pack_reads == SRGB_READS_SHADER && d3d_gl_fade_pair(pack_text(r->vs_text), pack_text(r->ps_text)))
            n = pack_add(n, r, r->srgb_key | PACK_FADE_KEY, 0);
        if (pack_reads == SRGB_READS_SHADER || (reads && !pack_reversible(r))) {
            n = pack_add(n, r, r->srgb_key, 0);
            if (left) n = pack_add(n, r, r->srgb_key | left, 0);
            continue;
        }
        listed[i] = 1;
        for (uint32_t bits = pack_reads == SRGB_READS_HARDWARE ? 0 : reads;; bits = (bits - 1u) & reads) {
            uint32_t j = 0;                /* an earlier record of the pair has this variant */
            while (j < i && !(listed[j] && from[j].vs_key == r->vs_key && from[j].ps_key == r->ps_key && from[j].mask == r->mask &&
                              from[j].alpha_mode == r->alpha_mode && (from[j].srgb_key & ~0xffffu) == high &&
                              (from[j].srgb_key & bits) == bits)) ++j;
            if (j == i) n = pack_add(n, r, high | bits, reads != 0);
            if (j == i && left) n = pack_add(n, r, high | bits | left, reads != 0);
            if (!bits) break;
        }
    }
    uint32_t base_count = n;
    for (uint32_t i = port; pack_reads != SRGB_READS_SHADER && i < base_count; ++i) {
        pack_record base = pack_records[i];
        uint32_t text_key = pack_items[i].text_key;
        if (base.srgb_key & ((1u << 20) | (1u << 21) | (1u << 23))) continue;
        if (base.ps_key != UINT64_C(0xbbd2f62f47c9b06e) && base.ps_key != UINT64_C(0x4f145fe7b381179f)) continue;
        unsigned combinations = base.ps_key == UINT64_C(0x4f145fe7b381179f) ? 8u : 2u;
        for (unsigned v = 1; v < combinations; ++v) {
            uint32_t key = base.srgb_key | ((v & 1u) ? 1u << 20 : 0) | ((v & 2u) ? 1u << 21 : 0) | ((v & 4u) ? 1u << 23 : 0);
            uint32_t at = n;
            n = pack_add(n, &base, key, 0);
            pack_items[at].text_key = text_key;
        }
    }
    free(listed);
    return n;
}

static int pack_key_order(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static uint32_t pack_sid_of(uint64_t key)
{
    uint32_t lo = 0, hi = pack_sids;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (pack_sid_key[mid] < key) lo = mid + 1; else hi = mid;
    }
    return key && lo < pack_sids && pack_sid_key[lo] == key ? lo : PACK_NONE;
}

/* Inflates the pack, names every program for this driver and looks which binaries exist. */
static int pack_open(void)
{
    size_t packed = (size_t)(program_pack_end - program_pack_begin);
    const uint32_t *head = (const uint32_t *)program_pack_begin;
    if (packed < 24 || head[0] != PACK_MAGIC || head[1] != PACK_VERSION || !head[3]) return 0;
    uint32_t texts = head[2], count = head[3], raw_bytes = head[4], blob = head[5];
    uLongf got = raw_bytes;
    pack_raw = (uint8_t *)malloc(raw_bytes);
    if (!pack_raw || uncompress(pack_raw, &got, program_pack_begin + 24, (uLong)(packed - 24)) != Z_OK || got != raw_bytes ||
        (uint64_t)count * sizeof(pack_record) + 4ull * texts + blob != raw_bytes) {
        void_log("[progpack] unreadable pack ignored");
        free(pack_raw); pack_raw = NULL;
        return 0;
    }
    pack_text_at = (const uint32_t *)(pack_raw + count * sizeof *pack_records);
    pack_texts = (const char *)(pack_text_at + texts);
    count = pack_list((const pack_record *)pack_raw, count);
    pack_sid_key = (uint64_t *)malloc(2u * count * sizeof *pack_sid_key);
    program_t *p = (program_t *)calloc(1, sizeof *p);
    if (!pack_sid_key || !p) void_fatal("program pack: out of memory");
    uint32_t keys = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const pack_record *r = &pack_records[i];
        memset(p->attr_usage, 0, sizeof p->attr_usage);
        memset(p->attr_index, 0, sizeof p->attr_index);
        p->attr_count = (int)r->attr_count;
        for (uint32_t k = 0; k < r->attr_count && k < 16; ++k) { p->attr_usage[k] = r->usage[k]; p->attr_index[k] = r->index[k]; }
        p->srgb_key = r->srgb_key;
        const char *vs, *ps;
        char *made;
        pack_item_texts(i, &vs, &ps, &made);
        program_key(vs, ps, p, pack_items[i].key);
        free(made);
        char path[1200];
        binary_path(pack_items[i].key, path, sizeof path);
        atomic_init(&pack_items[i].state, access(path, F_OK) ? PACK_MISSING : PACK_STORED);
        if (r->vs_key && r->ps_key) { pack_sid_key[keys++] = r->vs_key; pack_sid_key[keys++] = r->ps_key; }
    }
    free(p);
    qsort(pack_sid_key, keys, sizeof *pack_sid_key, pack_key_order);
    for (uint32_t i = 0; i < keys; ++i)
        if (!pack_sids || pack_sid_key[pack_sids - 1] != pack_sid_key[i]) pack_sid_key[pack_sids++] = pack_sid_key[i];
    pack_sid_shader = (d3d_shader **)calloc(pack_sids + 1, sizeof *pack_sid_shader);
    pack_sid_first = (uint32_t *)calloc(pack_sids + 2, sizeof *pack_sid_first);
    pack_sid_records = (uint32_t *)malloc((2u * count + 1) * sizeof *pack_sid_records);
    if (!pack_sid_shader || !pack_sid_first || !pack_sid_records) void_fatal("program pack: out of memory");
    for (uint32_t i = 0; i < count; ++i) {
        int both = pack_records[i].vs_key && pack_records[i].ps_key;
        uint32_t v = pack_items[i].vs_sid = both ? pack_sid_of(pack_records[i].vs_key) : PACK_NONE;
        uint32_t q = pack_items[i].ps_sid = both ? pack_sid_of(pack_records[i].ps_key) : PACK_NONE;
        if (both) { ++pack_sid_first[v + 2]; ++pack_sid_first[q + 2]; }
    }
    for (uint32_t i = 2; i <= pack_sids + 1; ++i) pack_sid_first[i] += pack_sid_first[i - 1];
    for (uint32_t i = 0; i < count; ++i) if (pack_items[i].vs_sid != PACK_NONE) {
        pack_sid_records[pack_sid_first[pack_items[i].vs_sid + 1]++] = i;
        pack_sid_records[pack_sid_first[pack_items[i].ps_sid + 1]++] = i;
    }
    pack_count = count;
    return 1;
}

/* The context is current on this thread, not the render thread's: the names in
 * parentheses go past the wrappers of d3d9_glcensus.inc and d3d9_thread_check.inc. */
static GLuint pack_shader(GLenum type, const char *source)
{
    GLuint shader = (glCreateShader)(type);
    char *adjusted = lod_source(source);
    const char *text = adjusted ? adjusted : source;
    char *old = NULL;
    if (d3d_gl_gles_minor() < 1 && !strncmp(text, "#version 310 es", 15) && (old = strdup(text))) { old[10] = '0'; text = old; }
    (glShaderSource)(shader, 1, &text, NULL);
    free(old);
    free(adjusted);
    (glCompileShader)(shader);
    return shader;
}

static int pack_build(uint32_t at)
{
    const pack_record *r = &pack_records[at];
    char path[1200];
    binary_path(pack_items[at].key, path, sizeof path);
    if (!access(path, F_OK)) return 1;     /* a draw came first */
    const char *vs_text, *ps_text;
    char *made;
    pack_item_texts(at, &vs_text, &ps_text, &made);
    GLuint vs = pack_shader(GL_VERTEX_SHADER, vs_text), ps = pack_shader(GL_FRAGMENT_SHADER, ps_text);
    GLuint gl = (glCreateProgram)();
    free(made);
    (glAttachShader)(gl, vs);
    (glAttachShader)(gl, ps);
    const char *name = pack_items[at].port ? "" : pack_text(r->names);
    for (uint32_t i = 0; *name; ++i) {
        const char *end = strchr(name, '\n');
        char one[64];
        size_t n = end ? (size_t)(end - name) : strlen(name);
        if (n >= sizeof one) n = sizeof one - 1;
        memcpy(one, name, n); one[n] = 0;
        (glBindAttribLocation)(gl, i, one);
        name += n + (end != NULL);
    }
    (glProgramParameteri)(gl, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    unsigned trace = 0, active = 0;
    if (pack_test_workers) {
        trace = atomic_fetch_add(&pack_link_serial, 1) & 15u;
        active = atomic_fetch_add(&pack_links_active, 1) + 1u;
        atomic_store(&pack_link_ring[trace][0], at);
        atomic_store(&pack_link_ring[trace][1], (uint32_t)gettid());
        atomic_store(&pack_link_ring[trace][2], 1);
        void_log("[progpack] link entry=%u key=%016llx%016llx vs=%016llx ps=%016llx tid=%d active=%u ring=%u",
                 at, (unsigned long long)pack_items[at].key[0], (unsigned long long)pack_items[at].key[1],
                 (unsigned long long)r->vs_key, (unsigned long long)r->ps_key, gettid(), active, trace);
        void_log_flush();
    }
    (glLinkProgram)(gl);
    if (pack_test_workers) {
        atomic_store(&pack_link_ring[trace][2], 0);
        atomic_fetch_sub(&pack_links_active, 1);
        void_log("[progpack] linked entry=%u tid=%d", at, gettid());
    }
    GLint ok = 0, length = 0;
    (glGetProgramiv)(gl, GL_LINK_STATUS, &ok);
    if (ok) (glGetProgramiv)(gl, GL_PROGRAM_BINARY_LENGTH, &length);
    void *data = length > 0 && length <= (64 << 20) ? malloc((size_t)length) : NULL;
    GLsizei written = 0;
    GLenum format = 0;
    if (data) (glGetProgramBinary)(gl, length, &written, &format, data);
    ok = written > 0 && binary_write(pack_items[at].key, format, data, written);
    if (written > 0 && !ok) atomic_store(&pack_stop, 1);
    free(data);
    (glDeleteProgram)(gl);
    (glDeleteShader)(vs);
    (glDeleteShader)(ps);
    return ok;
}

/* Under pack_lock. The race counter moves once a frame; a second without a step is no race. */
static int pack_racing(void)
{
    static unsigned seen;
    static uint64_t moved;
    unsigned now = port_fps_race_frames();
    uint64_t time = void_perf_now_ns();
    if (now != seen) { seen = now; moved = time; }
    return moved && time - moved < 1000000000ull;
}

/* The next program to build, PACK_LATER (a race runs and nothing of it is missing, or the app is paused) or PACK_NONE. */
static uint32_t pack_next(void)
{
    uint32_t pick = PACK_NONE;
    if (atomic_load(&pack_stop)) return PACK_NONE;
    if (void_audio_pause_state() & 1u) return PACK_LATER;   /* the app is in the background */
    pthread_mutex_lock(&pack_lock);
    for (uint32_t i = 0; i < pack_count; ++i) {
        if (pack_test_workers && pack_test_entry >= 0 && i != (uint32_t)pack_test_entry) continue;
        if (atomic_load_explicit(&pack_items[i].state, memory_order_relaxed) != PACK_MISSING) continue;
        if (atomic_load_explicit(&pack_items[i].live, memory_order_relaxed)) { pick = i; break; }
        if (pick == PACK_NONE) pick = i;
    }
    if (pick != PACK_NONE && !atomic_load_explicit(&pack_items[pick].live, memory_order_relaxed) && pack_racing()) pick = PACK_LATER;
    if (pick < PACK_LATER) atomic_store(&pack_items[pick].state, PACK_BUILDING);
    pthread_mutex_unlock(&pack_lock);
    return pick;
}

static void pack_low_priority(void)
{
    /* All cores: the thread that made this one may be bound to a big core. */
    cpu_set_t all;
    CPU_ZERO(&all);
    for (int i = 0; i < CPU_SETSIZE; ++i) CPU_SET(i, &all);
    sched_setaffinity(0, sizeof all, &all);
    setpriority(PRIO_PROCESS, (id_t)gettid(), 10);
}

#include "d3d9_palette_probe.inc"

static void *pack_worker(void *unused)
{
    (void)unused;
    pthread_setname_np(pthread_self(), "ss-progpack");
    pack_low_priority();
    EGLDisplay display = (eglGetDisplay)(EGL_DEFAULT_DISPLAY);
    const EGLint want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
    const EGLint size[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    const EGLint version[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_MINOR_VERSION_KHR, d3d_gl_gles_minor(), EGL_NONE };
    EGLConfig config;
    EGLint n = 0;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    if ((eglChooseConfig)(display, want, &config, 1, &n) && n) {
        context = (eglCreateContext)(display, config, EGL_NO_CONTEXT, version);
        surface = (eglCreatePbufferSurface)(display, config, size);
    }
    if (context == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE || !(eglMakeCurrent)(display, surface, surface, context)) {
        void_log("[progpack] no context for the builder: EGL error %04X", (unsigned)(eglGetError)());
    } else {
        palette_precision_probe();
        for (uint32_t at; !unused && (at = pack_next()) != PACK_NONE;) {
            if (at == PACK_LATER) { usleep(200000); continue; }
            int ok = pack_build(at);
            atomic_store(&pack_items[at].state, ok ? PACK_STORED : PACK_FAILED);
            atomic_fetch_add(ok ? &pack_built : &pack_failed, 1);
        }
    }
    (eglMakeCurrent)(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (surface != EGL_NO_SURFACE) (eglDestroySurface)(display, surface);
    if (context != EGL_NO_CONTEXT) (eglDestroyContext)(display, context);
    (eglReleaseThread)();
    return NULL;
}

/* The cache was in the shared storage once (android_main.c): its files go, nothing else. */
static void pack_remove_old_cache(void)
{
    char path[1100];
    if (!void_cache_dir_old()) return;
    snprintf(path, sizeof path, "%s/programs", void_cache_dir_old());
    DIR *d = opendir(path);
    if (!d) return;
    unsigned removed = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL;)
        if (binary_file_name(e->d_name) || !strcmp(e->d_name, "driver") || !strcmp(e->d_name, "driver.part"))
            removed += !unlinkat(dirfd(d), e->d_name, 0);
    closedir(d);
    rmdir(path);                           /* only when nothing else is in there */
    rmdir(void_cache_dir_old());
    void_log("[progpack] %u files of the old program cache removed", removed);
}

static void *pack_main(void *unused)
{
    (void)unused;
    pthread_setname_np(pthread_self(), "ss-progpack");
    pack_low_priority();
    uint64_t start = void_perf_now_ns();
    if (!pack_open()) { pack_remove_old_cache(); return NULL; }
    int probe_cached = palette_probe_cached();
    uint32_t missing = 0;
    for (uint32_t i = 0; i < pack_count; ++i) missing += atomic_load(&pack_items[i].state) == PACK_MISSING;
    static const char *const reads[] = { "", "in the shader", "partly in hardware", "in hardware" };
    void_log("[progpack] %u programs known, %u to build (%.0f ms to look); sRGB reads %s", pack_count, missing,
             (void_perf_now_ns() - start) / 1e6, reads[pack_reads]);
    atomic_store_explicit(&pack_ready, 1, memory_order_release);
    struct statvfs space;
    if (missing && !statvfs(void_cache_dir(), &space) && (uint64_t)space.f_bavail * space.f_frsize < PACK_FREE_SPACE) {
        void_log("[progpack] nothing is built: %.0f MB of storage left", (double)space.f_bavail * space.f_frsize / 1048576.0);
        missing = 0;
    }
    if (missing) {
        pthread_t more[PACK_THREADS - 1];
        int made = 0;
        int workers = pack_test_workers ? pack_test_workers : PACK_THREADS;
        for (int i = 0; i < workers - 1; ++i) made += !pthread_create(&more[made], NULL, pack_worker, NULL);
        pack_worker(NULL);
        for (int i = 0; i < made; ++i) pthread_join(more[i], NULL);
        void_log("[progpack] %u built, %u failed in %.1f s%s", atomic_load(&pack_built), atomic_load(&pack_failed),
                 (void_perf_now_ns() - start) / 1e9, atomic_load(&pack_stop) ? "; stopped, a binary could not be stored" : "");
    }
    if (!missing && !probe_cached) pack_worker((void *)1);
    free(pack_raw);
    pack_raw = NULL;
    pack_remove_old_cache();
    return NULL;
}

static void *pack_clean(void *unused)
{
    (void)unused;
    pthread_setname_np(pthread_self(), "ss-progpack");
    pack_low_priority();
    pack_remove_old_cache();
    return NULL;
}

/* For the log line of a program that a draw had to wait for. */
static const char *pack_knows(const uint64_t key[2])
{
    if (!atomic_load_explicit(&pack_ready, memory_order_acquire)) return "pack not open";
    for (uint32_t i = 0; i < pack_count; ++i) if (pack_items[i].key[0] == key[0] && pack_items[i].key[1] == key[1]) {
        static const char *const names[] = { "in the pack, not built yet", "in the pack, being built", "in the pack, stored", "in the pack, failed" };
        return names[atomic_load_explicit(&pack_items[i].state, memory_order_relaxed)];
    }
    return "not in the pack";
}

/* First use of the binary cache, on the render thread: the driver has its name. */
static void pack_start(void)
{
    char path[1100];
    snprintf(path, sizeof path, "%s/no-program-pack", void_data_dir());
    void *(*run)(void *) = pack_main;
    if (!access(path, F_OK)) { void_log("[progpack] off"); run = pack_clean; }
    else if ((pack_reads = d3d_gl_srgb_reads()) == SRGB_READS_LEGACY) {
        void_log("[progpack] off: option gles-srgb-legacy");
        run = pack_clean;
    }
    /* A named QA profile and flag are both required to bypass the fallback. */
    const char *profile = strrchr(void_data_dir(), '/');
    snprintf(path, sizeof path, "%s/program-pack-test", void_data_dir());
    FILE *test = profile && !strncmp(profile + 1, "userdata-", 9) ? fopen(path, "r") : NULL;
    if (test) {
        int workers, entry;
        if (fscanf(test, "%d %d", &workers, &entry) == 2 && workers >= 1 && workers <= PACK_THREADS && entry >= -1) {
            pack_test_workers = workers;
            pack_test_entry = entry;
            char directory[1100];
            snprintf(directory, sizeof directory, "%s/programs", void_cache_dir());
            DIR *cache = opendir(directory);
            unsigned removed = 0;
            if (cache) {
                for (struct dirent *e; (e = readdir(cache)) != NULL;)
                    if (binary_file_name(e->d_name)) removed += !unlinkat(dirfd(cache), e->d_name, 0);
                closedir(cache);
            }
            void_log("[progpack] QA cold compile workers=%d entry=%d removed=%u port program binaries", workers, entry, removed);
        }
        fclose(test);
    }
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    /* Midgard's compiler can crash linking unused pack permutations in background contexts. */
    if (run == pack_main && !pack_test_workers && gpu && strstr(gpu, "Mali-T")) {
        void_log("[progpack] off: Midgard compiler; shaders compile on demand");
        run = pack_clean;
    }
    pack_g76 = gpu && strstr(gpu, "Mali-G76");
    pthread_t thread;
    if (run == pack_main) palette_probe_prepare();
    if (!pthread_create(&thread, NULL, run, NULL)) pthread_detach(thread);
}

/* ------------------------------------------------ render thread: loading ahead */
static int program_dump_on(void)
{
    static int enabled = -1;
    if (enabled < 0) {
        char flag[1200];
        snprintf(flag, sizeof flag, "%s/program-dump", void_data_dir());
        enabled = access(flag, F_OK) == 0;
    }
    return enabled;
}

static uint32_t *pack_waiting, pack_waiting_count, pack_loaded;
static int pack_bound;

/* Marks the records of a new shader whose other half exists too: the builders take them first, the pump loads them. */
static void pack_note_live(uint32_t sid)
{
    for (uint32_t k = pack_sid_first[sid]; k < pack_sid_first[sid + 1]; ++k) {
        uint32_t at = pack_sid_records[k];
        pack_item *item = &pack_items[at];
        if (item->waiting || !pack_sid_shader[item->vs_sid] || !pack_sid_shader[item->ps_sid]) continue;
        atomic_store_explicit(&item->live, 1, memory_order_relaxed);
        if (pack_records[at].group > 1 || item->late) continue;
        item->waiting = 1;
        pack_waiting[pack_waiting_count++] = at;
    }
}

/* The sRGB bits for samplers without a texture (d3d_gl_srgb_key): the fullest variant seen in a run, else predicted. */
static uint32_t pack_usual_srgb(uint32_t ps_sid)
{
    const pack_record *best = NULL;
    for (uint32_t k = pack_sid_first[ps_sid]; k < pack_sid_first[ps_sid + 1]; ++k) {
        const pack_record *r = &pack_records[pack_sid_records[k]];
        if (pack_items[pack_sid_records[k]].ps_sid != ps_sid) continue;
        if (!best || r->group < best->group || (r->group == best->group &&
            __builtin_popcount(r->srgb_key & 0xffffu) > __builtin_popcount(best->srgb_key & 0xffffu))) best = r;
    }
    return best ? SRGB_USUAL_KNOWN | (best->srgb_key & 0xffffu) : 0;
}

static void pack_bind(d3d_shader *s)
{
    uint32_t sid = s->pack_sid = pack_sid_of(s->code_key);
    if (sid == PACK_NONE) return;
    /* With hardware reads the missing and black textures stay out of the key, as they always were there. */
    if (s->pixel && pack_reads == SRGB_READS_SHADER) s->srgb_usual = pack_usual_srgb(sid);
    pack_sid_shader[sid] = s;
    pack_note_live(sid);
}

/* The game makes the same shader again for every container that has it: 4600 objects in a race, some 900 of
 * them different. All of them draw as the first one (d3d_shader.same), so a pair needs one program. */
static d3d_shader *shader_codes[4096];     /* render thread: the first object of each code, by code_key */

static void run_shader_created(void *args)
{
    d3d_shader *s = *(d3d_shader **)args;
    if (s->same) return;
    s->code_key = shader_normal_key(s->bytecode, s->size);
    s->pack_sid = PACK_NONE;
    d3d_shader **slot = &shader_codes[s->code_key & 4095u];
    if (s->code_key) for (d3d_shader *first = *slot; first; first = first->next_code)
        if (first->code_key == s->code_key && first->pixel == s->pixel && first->lib == s->lib && !strcmp(first->source, s->source)) {
            s->same = first;
            ++first->copies;
            return;
        }
    s->same = s;
    s->next_code = *slot;
    *slot = s;
    if (pack_bound) pack_bind(s);
}

void d3d_shader_created(d3d_shader *s) { if (!cdr_renderer_is_vulkan()) d3d_rt_call(run_shader_created, &s, sizeof s); }

/* The last object of a code goes, and its programs with it. */
static void pack_forget_shader(d3d_shader *s)
{
    if (!s->same) return;                  /* Vulkan */
    for (d3d_shader **slot = &shader_codes[s->code_key & 4095u]; *slot; slot = &(*slot)->next_code)
        if (*slot == s) { *slot = s->next_code; break; }
    if (s->pack_sid != PACK_NONE && pack_sid_shader[s->pack_sid] == s) pack_sid_shader[s->pack_sid] = NULL;
}

/* Reset deleted every program: those of the live shaders are loaded again. */
static void pack_programs_dropped(void)
{
    if (pack_bound) for (uint32_t i = 0; i < pack_sids; ++i) if (pack_sid_shader[i]) pack_note_live(i);
}

/* Once a frame on the render thread, after the present. */
void d3d_progpack_pump(void)
{
    static uint64_t last;
    if (!pack_bound) {
        if (!atomic_load_explicit(&pack_ready, memory_order_acquire)) return;
        pack_waiting = (uint32_t *)malloc((pack_count + 1u) * sizeof *pack_waiting);
        if (!pack_waiting) return;
        pack_bound = 1;
        for (uint32_t i = 0; i < 4096; ++i) for (d3d_shader *s = shader_codes[i]; s; s = s->next_code) pack_bind(s);
    }
    if (program_dump_on()) return;         /* the dump sees programs in link_program, at their first draw */
    if (!pack_waiting_count) { last = 0; return; }
    uint64_t start = void_perf_now_ns(), wall = last ? start - last : 0, budget = wall > 70000000ull ? wall / 8 : 2000000ull;
    int fps = port_fps_effective();
    if (fps > 60) budget = budget * 60 / fps;
    last = start;
    uint32_t kept = 0, loaded = 0;
    for (uint32_t i = 0; i < pack_waiting_count; ++i) {
        uint32_t at = pack_waiting[i];
        pack_item *item = &pack_items[at];
        d3d_shader *vs = pack_sid_shader[item->vs_sid], *ps = pack_sid_shader[item->ps_sid];
        int state = atomic_load_explicit(&item->state, memory_order_acquire);
        if (!vs || !ps || state == PACK_FAILED) { item->waiting = 0; continue; }
        if (state != PACK_STORED || (loaded && void_perf_now_ns() - start > budget)) { pack_waiting[kept++] = at; continue; }
        item->waiting = 0;
        const pack_record *r = &pack_records[at];
        program_t **slot = program_slot(vs, ps, r->mask, 0, r->alpha_mode, r->srgb_key), *p = *slot;
        while (p && !program_is(p, vs, ps, r->mask, 0, r->alpha_mode, r->srgb_key)) p = p->next;
        if (p && p->gl) continue;
        if (p) {
            program_t **remove = slot;
            while (*remove != p) remove = &(*remove)->next;
            *remove = p->next; destroy_program(p);
        }
        link_cached_only = 1;
        p = link_program(vs, ps, r->mask, 0, 0, 0, r->alpha_mode, r->srgb_key);
        link_cached_only = 0;
        ++loaded;
        if (!p || !p->gl) {
            if (p) destroy_program(p);
            atomic_store(&item->state, PACK_FAILED); continue;
        }
        p->next = *slot;
        *slot = p;
        ++pack_loaded;
    }
    pack_waiting_count = kept;
    if (loaded) {
        glUseProgram(0);
        d3d_shader_forget_current();
        if (!kept || !(pack_loaded % 50u)) void_log("[progpack] %u programs loaded ahead, %u waiting", pack_loaded, kept);
    }
}

/* ------------------------------------------------ collecting records
 * userdata/program-dump: every program the game draws with is written once to
 * <userdata>/programdump, the input of tools/build_program_pack.py. */
static void program_dump(const d3d_shader *vs, const d3d_shader *ps, const program_t *p, const char *vs_text, const char *ps_text)
{
    static unsigned order;
    if (!program_dump_on()) return;
    uint64_t key[2];
    program_key_of(0, vs_text, ps_text, p, key);
    char path[1200], directory[1100];
    snprintf(directory, sizeof directory, "%s/programdump", void_data_dir());
    mkdir(directory, 0775);
    snprintf(path, sizeof path, "%s/programdump/%016llx%016llx.txt", void_data_dir(), (unsigned long long)key[0], (unsigned long long)key[1]);
    if (!access(path, F_OK)) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "SSPROG1\norder %u\nframe %u\nvs %016llx\nps %016llx\nmask %x\nalpha %d\nsrgb %x\nattr %d\n", order++,
        d3d_rt_device() ? d3d_rt_device()->frame : 0, (unsigned long long)(vs ? shader_normal_key(vs->bytecode, vs->size) : 0),
        (unsigned long long)(ps ? shader_normal_key(ps->bytecode, ps->size) : 0), p->bgra_mask, p->alpha_mode, p->srgb_key, p->attr_count);
    for (int i = 0; i < p->attr_count; ++i)
        fprintf(f, "%d %d %s\n", p->attr_usage[i], p->attr_index[i],
            !vs ? "-" : vs->lib ? vs->lib->attr[i].name : vs->parse->attributes[i].name);
    d3d_device *dev = d3d_rt_device();     /* why the sRGB bits are what they are */
    if (dev) for (int s = 0; s < 16; ++s) {
        const d3d_texture *tex = (const d3d_texture *)dev->st.textures[s];
        if (dev->st.ss[s][11] || tex)
            fprintf(f, "sampler %d srgb=%u gl=%d format=%x levels=%u\n", s, dev->st.ss[s][11], tex ? (int)tex->gl : -1, tex ? tex->format : 0, tex ? tex->levels : 0);
    }
    fprintf(f, "text %zu %zu\n", strlen(vs_text), strlen(ps_text));
    fputs(vs_text, f);
    fputs(ps_text, f);
    fclose(f);
}
