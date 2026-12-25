/* DXT textures as ASTC blocks on GPUs without S3TC (included by d3d9_resource.c).
 *
 * Mali and PowerVR sample ASTC but not DXT. Every DXT level used to be decoded to RGBA8 there, 4 to 8 times its
 * size, and the largest one or two levels were left out to save memory: the picture showed textures of half or a
 * quarter of the resolution. A DXT block now becomes an ASTC block on its way to the render thread (dxt_astc.h), at
 * RGBA8's quality for DXT1 and a quarter of its size. Test flag: userdata/gles-astc = 0.
 *
 * DXT4 and DXT5 levels that the player had converted in advance in the launcher (android/texconv) come from that
 * file instead: the same blocks from a slower search, with a more exact transparency. */
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "dxt_astc.h"
#include "../texconv/sstc.h"

static const d3d_native_format astc_storage = {FOURCC('A','S','T','C'), GL_COMPRESSED_RGBA_ASTC_4x4_KHR, 4, 4, 16, 1};
static dxt_astc_tables astc_tables;
static pthread_once_t astc_once = PTHREAD_ONCE_INIT;
static void astc_init(void) { dxt_astc_init(&astc_tables); }

/* The blocks hold 8 bits a channel. Without this the GPU decodes them to 16-bit floats, which take twice the texture cache. */
static void astc_decode_8bit(GLenum target)
{
    static int available = -1;
    if (available < 0) {
        const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
        available = extensions && strstr(extensions, "GL_EXT_texture_compression_astc_decode_mode") != NULL;
        void_log("[texture] ASTC decode mode: %s", available ? "8 bits" : "the driver's own");
    }
    if (available) glTexParameteri(target, 0x8F69 /* TEXTURE_ASTC_DECODE_PRECISION_EXT */, GL_RGBA8);
}

/* The converted textures: the whole file mapped, for as long as the process lives. */
static struct { const uint8_t *data; const sstc_entry *index; uint32_t count; uint64_t blocks_end; } astc_file;
static pthread_once_t astc_file_once = PTHREAD_ONCE_INIT;

static void astc_file_open(void)
{
    const char *root = getenv("PORT_TEXTURE_CACHE_ROOT");
    char path[1024];
    if (!root || !*root || snprintf(path, sizeof path, "%s/" SSTC_DIR "/" SSTC_FILE, root) >= (int)sizeof path) return;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat st;
    sstc_header h;
    const char *problem = "not a converted texture file";
    if (!fstat(fd, &st) && pread(fd, &h, sizeof h, 0) == (ssize_t)sizeof h && h.magic == SSTC_MAGIC && h.version == SSTC_VERSION &&
        h.entry_count <= 1u << 24 && h.file_size <= (uint64_t)st.st_size && h.index_offset >= sizeof h && !(h.index_offset & 15) &&
        h.index_offset <= h.file_size && h.file_size - h.index_offset == (uint64_t)h.entry_count * sizeof(sstc_entry)) {
        void *map = mmap(NULL, (size_t)h.file_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            astc_file.data = (const uint8_t *)map;
            astc_file.index = (const sstc_entry *)(astc_file.data + h.index_offset);
            astc_file.blocks_end = h.index_offset;
            astc_file.count = h.entry_count;
            problem = h.flags & SSTC_COMPLETE ? "complete" : "stopped half way";
        } else problem = "mmap failed";
    }
    close(fd);
    void_log("[texture] converted in advance: %u levels, %.1f MiB, %s", astc_file.count,
        astc_file.data ? (double)h.converted_bytes / 1048576.0 : 0.0, problem);
}

/* The converted blocks of a whole level; NULL: convert it now. */
static const uint8_t *astc_file_find(int kind, uint32_t w, uint32_t h, const uint8_t *data, uint32_t size)
{
    pthread_once(&astc_file_once, astc_file_open);
    if (!astc_file.count) return NULL;
    uint64_t key = sstc_key(data, size, kind);
    uint32_t low = 0, high = astc_file.count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (astc_file.index[middle].key < key) low = middle + 1;
        else high = middle;
    }
    if (low == astc_file.count) return NULL;
    const sstc_entry *e = &astc_file.index[low];
    if (e->key != key || e->width != w || e->height != h || e->source != kind || e->encoding != SSTC_ASTC_4X4 || e->bytes != size ||
        e->offset > astc_file.blocks_end || e->bytes > astc_file.blocks_end - e->offset) return NULL;
    return astc_file.data + e->offset;
}

/* 1, 3 or 5 for a texture whose blocks are converted, 0 for the others. The game's thread. */
static int astc_kind(const d3d_texture *t, int every_level_supplied)
{
    if (cdr_renderer_is_vulkan() || !every_level_supplied || t->native ||
        (t->target != GL_TEXTURE_2D && t->target != GL_TEXTURE_CUBE_MAP) ||
        (t->usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_AUTOGENMIPMAP))) return 0;
    int kind = t->fmt->conv == CONV_DXT1 ? 1 : t->fmt->conv == CONV_DXT3 ? 3 : t->fmt->conv == CONV_DXT5 ? 5 : 0;
    return d3d_gl_limits.astc_dxt >> kind & 1 ? kind : 0;
}

typedef struct { d3d_texture *t; uint32_t face, level, x, y, w, h, size; } astc_upload_args;

static void run_astc_upload(void *args)
{
    const astc_upload_args *a = (const astc_upload_args *)args;
    static uint64_t uploads, bytes, rgba;
    uint64_t start = void_perf_now_ns();
    d3d_gl_before_upload(a->t->gl);
    d3d_gl_upload_unit();
    glBindTexture(a->t->target, a->t->gl);
    glCompressedTexSubImage2D(face_target(a->t, a->face), (GLint)a->level, (GLint)a->x, (GLint)a->y, (GLsizei)a->w,
        (GLsizei)a->h, astc_storage.internal, (GLsizei)a->size, a + 1);
    GLenum error = d3d_gl_upload_error();
    if (error) void_log("[texture] ASTC upload %ux%u at %u,%u level %u: GL error %04X", a->w, a->h, a->x, a->y, a->level, error);
    void_perf_add(VOID_PERF_TEXTURE, void_perf_now_ns() - start, a->size);
    bytes += a->size;
    rgba += (uint64_t)a->w * a->h * 4;
    if (!(uploads++ % 1024)) void_log("[texture] DXT as ASTC: uploads %llu, %.1f MiB (RGBA8 %.1f MiB)", (unsigned long long)uploads,
        (double)bytes / 1048576.0, (double)rgba / 1048576.0);
}

/* A rectangle of a level (`level` counts the levels the GPU has). The game's thread. */
static void astc_upload(d3d_texture *t, int kind, uint32_t face, uint32_t level, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
    const uint8_t *data, uint32_t pitch)
{
    uint32_t size = d3d_native_size(&astc_storage, w, h);
    astc_upload_args *a = (astc_upload_args *)d3d_rt_begin(run_astc_upload, (uint32_t)sizeof *a + size);
    *a = (astc_upload_args){ t, face, level, x, y, w, h, size };
    const uint8_t *ready = NULL;
    if (kind != 1) {                                   /* blocks as large as ASTC blocks */
        uint32_t lw, lh;
        level_dims(t->width, t->height, level + TEX_RT(t)->astc_skip, &lw, &lh);
        if (w == lw && h == lh && pitch == (w + 3) / 4 * 16) ready = astc_file_find(kind, w, h, data, size);
    }
    if (ready) memcpy(a + 1, ready, size);
    else {
        pthread_once(&astc_once, astc_init);
        dxt_astc_convert(&astc_tables, kind, 0, data, w, h, pitch, (uint8_t *)(a + 1));
    }
    d3d_rt_commit();
}
