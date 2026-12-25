/* The textures converted in advance, shared by the launcher's converter (android/texconv/sstexconv.cpp,
 * libsstexconv.so) and the game's GLES renderer (android/host/d3d9_astc.inc).
 *
 * The game keeps its textures as DDS files inside its .ark archives and copies each level's DXT blocks unchanged
 * into a locked Direct3D surface. For a GPU without S3TC (Mali, PowerVR) the renderer turns them into ASTC blocks
 * while the game loads (dxt_astc.h). That is exact enough for DXT1. A DXT4 or DXT5 block whose alpha varies does
 * not fit into an ASTC block without loss, and the search for the best ASTC block takes 20 times as long as the
 * direct conversion. The converter does this search once, on the device, for every DXT4 and DXT5 level where it
 * finds something better, and files the result under a hash of the original bytes. The renderer looks a level up
 * here first. The game's own files are never changed, and a level that is not found is converted while loading, so
 * a conversion that was stopped half way, or one of another version of the game, does no harm.
 *
 * <folder>/port_textures/textures.sstc, little-endian:
 *   sstc_header (128 bytes)
 *   the levels' blocks, 16-byte aligned, between them the indexes of earlier checkpoints
 *   entry_count sstc_entry records sorted by key, at index_offset
 * The header is written last and only after everything it points at is on the storage. */
#ifndef SSTC_H
#define SSTC_H

#include <stdint.h>
#include <string.h>

#define SSTC_MAGIC 0x43545353u          /* "SSTC" */
#define SSTC_VERSION 1u
#define SSTC_DIR "port_textures"
#define SSTC_FILE "textures.sstc"
#define SSTC_COMPLETE 1u                /* flags: every archive was read to its end */

enum { SSTC_DXT1 = 1, SSTC_DXT3 = 3, SSTC_DXT5 = 5 };          /* DXT2 and DXT4 hold the same blocks as 3 and 5 */
enum { SSTC_ASTC_4X4 = 1 };                                    /* 16 bytes a block */

typedef struct {
    uint32_t magic, version, flags, entry_count;
    uint64_t index_offset, file_size;
    uint64_t signature;                 /* of the archives: names and sizes */
    uint64_t items_done, items_total;   /* archive entries read to their end, in order: where to go on */
    uint64_t source_bytes, converted_bytes;
    uint8_t reserved[128 - 72];
} sstc_header;

typedef struct {
    uint64_t key;
    uint64_t offset;                    /* from the start of the file */
    uint32_t source_bytes, bytes;
    uint16_t width, height;
    uint8_t source, encoding;
    uint16_t reserved;
} sstc_entry;

#if defined(__cplusplus)
static_assert(sizeof(sstc_header) == 128, "sstc_header");
static_assert(sizeof(sstc_entry) == 32, "sstc_entry");
#else
_Static_assert(sizeof(sstc_header) == 128, "sstc_header");
_Static_assert(sizeof(sstc_entry) == 32, "sstc_entry");
#endif

/* XXH64 (Yann Collet), written from its published specification. */
#define SSTC_P1 0x9E3779B185EBCA87ull
#define SSTC_P2 0xC2B2AE3D27D4EB4Full
#define SSTC_P3 0x165667B19E3779F9ull
#define SSTC_P4 0x85EBCA77C2B2AE63ull
#define SSTC_P5 0x27D4EB2F165667C5ull

static inline uint64_t sstc_rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static inline uint64_t sstc_read64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline uint32_t sstc_read32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint64_t sstc_round(uint64_t acc, uint64_t input)
{
    return sstc_rotl(acc + input * SSTC_P2, 31) * SSTC_P1;
}
static inline uint64_t sstc_merge(uint64_t acc, uint64_t val)
{
    return (acc ^ sstc_round(0, val)) * SSTC_P1 + SSTC_P4;
}

static inline uint64_t sstc_xxh64(const void *input, size_t len, uint64_t seed)
{
    const uint8_t *p = (const uint8_t *)input, *end = p + len;
    uint64_t h;
    if (len >= 32) {
        const uint8_t *limit = end - 32;
        uint64_t v1 = seed + SSTC_P1 + SSTC_P2, v2 = seed + SSTC_P2, v3 = seed, v4 = seed - SSTC_P1;
        do {
            v1 = sstc_round(v1, sstc_read64(p));
            v2 = sstc_round(v2, sstc_read64(p + 8));
            v3 = sstc_round(v3, sstc_read64(p + 16));
            v4 = sstc_round(v4, sstc_read64(p + 24));
            p += 32;
        } while (p <= limit);
        h = sstc_rotl(v1, 1) + sstc_rotl(v2, 7) + sstc_rotl(v3, 12) + sstc_rotl(v4, 18);
        h = sstc_merge(h, v1);
        h = sstc_merge(h, v2);
        h = sstc_merge(h, v3);
        h = sstc_merge(h, v4);
    } else {
        h = seed + SSTC_P5;
    }
    h += (uint64_t)len;
    for (; p + 8 <= end; p += 8) h = sstc_rotl(h ^ sstc_round(0, sstc_read64(p)), 27) * SSTC_P1 + SSTC_P4;
    if (p + 4 <= end) {
        h = sstc_rotl(h ^ (uint64_t)sstc_read32(p) * SSTC_P1, 23) * SSTC_P2 + SSTC_P3;
        p += 4;
    }
    for (; p < end; ++p) h = sstc_rotl(h ^ *p * SSTC_P5, 11) * SSTC_P1;
    h = (h ^ (h >> 33)) * SSTC_P2;
    h = (h ^ (h >> 29)) * SSTC_P3;
    return h ^ (h >> 32);
}

/* A level's key: its DXT bytes, seeded by their format. */
static inline uint64_t sstc_key(const void *dxt, size_t bytes, int source)
{
    return sstc_xxh64(dxt, bytes, 0x5353544300000000ull | (uint64_t)(unsigned)source);
}

static inline uint32_t sstc_blocks(uint32_t w, uint32_t h) { return ((w + 3) / 4) * ((h + 3) / 4); }
static inline uint32_t sstc_source_bytes(int source, uint32_t w, uint32_t h)
{
    return sstc_blocks(w, h) * (source == SSTC_DXT1 ? 8u : 16u);
}
static inline uint32_t sstc_encoded_bytes(uint32_t w, uint32_t h) { return sstc_blocks(w, h) * 16u; }

#endif
