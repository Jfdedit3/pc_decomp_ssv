/* Native zlib streams paired with the guest's independently allocated state. */
#ifdef SS_NATIVE_INFLATE_TEST
#include "ss_native_inflate_test.h"
#else
#include "host.h"
#include <zlib.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#endif

#define STREAM_LIMIT 128
#define SHADOW_LIMIT (32u * 1024u * 1024u)

typedef struct {
    uint8_t *data;
    size_t size;
} bytes;

typedef struct {
    uint32_t guest, state, version;
    int bits, used, shadow_failed, mismatch, native_end;
    z_stream z;
    bytes input, native_output, guest_output;
} stream_entry;

static stream_entry streams[STREAM_LIMIT];
static pthread_mutex_t stream_lock = PTHREAD_MUTEX_INITIALIZER;
#ifdef SS_NATIVE_INFLATE_TEST
static unsigned init_depth;
#else
static __thread unsigned init_depth;
#endif

typedef struct { const char *text; uint32_t v123, v122; } message_map;
static const message_map messages[] = {
    {"incorrect header check", 0x00d21c04, 0x01c9eb80},
    {"unknown compression method", 0x00d21c1c, 0x01c9ebac},
    {"invalid window size", 0x00d21c38, 0x01c9eb98},
    {"unknown header flags set", 0x00d21c68, 0x01c9eb64},
    {"header crc mismatch", 0x00d21c84, 0x01c9eb50},
    {"invalid block type", 0x00d21c98, 0x01c9eb3c},
    {"invalid stored block lengths", 0x00d21cac, 0x01c9eb1c},
    {"too many length or distance symbols", 0x00d21ccc, 0x01c9eaf8},
    {"invalid code lengths set", 0x00d21cf0, 0x01c9eadc},
    {"invalid bit length repeat", 0x00d21d0c, 0x01c9eac0},
    {"invalid literal/lengths set", 0x00d21d44, 0x01c9eaa4},
    {"invalid distances set", 0x00d21d60, 0x01c9ea8c},
    {"invalid literal/length code", 0x00d21d78, 0x01c9ea70},
    {"invalid distance code", 0x00d21d94, 0x01c9ea58},
    {"invalid distance too far back", 0x00d21dac, 0x01c9ea38},
    {"incorrect data check", 0x00d21dcc, 0x01c9ea20},
    {"incorrect length check", 0x00d21de4, 0x01c9ea08},
    {"need dictionary", 0x00d22060, 0x01c9ec60},
};

/* Host zlib may introduce a diagnostic absent from either old guest image.
 * Intern those strings in guest memory so the pointer stays valid after End. */
static uint32_t extra_messages[32];

static uint32_t guest_message(const char *msg, uint32_t version) {
    if (!msg) return 0;
    for (size_t i = 0; i < sizeof messages / sizeof messages[0]; ++i)
        if (!strcmp(msg, messages[i].text)) return version == 123 ? messages[i].v123 : messages[i].v122;
    size_t n = strlen(msg) + 1;
    for (unsigned i = 0; i < sizeof extra_messages / sizeof extra_messages[0]; ++i) {
        if (extra_messages[i] && !strcmp((const char *)GPTR(extra_messages[i]), msg)) return extra_messages[i];
        if (!extra_messages[i]) {
            if (n > UINT32_MAX) break;
            uint32_t address = void_galloc((uint32_t)n);
            if (!address) break;
            memcpy(GPTR(address), msg, n);
            extra_messages[i] = address;
            return address;
        }
    }
    void_log("[native-lib] cannot allocate inflate message: %s", msg);
    return 0;
}

static void clear_entry(stream_entry *e) {
    if (!e->used) return;
    inflateEnd(&e->z);
    free(e->input.data); free(e->native_output.data); free(e->guest_output.data);
    memset(e, 0, sizeof *e);
}

static stream_entry *find_entry(uint32_t guest, uint32_t version, uint32_t state) {
    for (unsigned i = 0; i < STREAM_LIMIT; ++i)
        if (streams[i].used && streams[i].guest == guest && streams[i].version == version &&
            streams[i].state == state) return &streams[i];
    return NULL;
}

static stream_entry *slot_for_init(uint32_t guest) {
    stream_entry *empty = NULL;
    for (unsigned i = 0; i < STREAM_LIMIT; ++i) {
        if (streams[i].used && streams[i].guest == guest) {
            clear_entry(&streams[i]); return &streams[i];
        }
        if (!streams[i].used && !empty) empty = &streams[i];
    }
    return empty;
}

static int append(bytes *b, const void *p, size_t n) {
    if (!n) return 1;
    if (n > SHADOW_LIMIT || b->size > SHADOW_LIMIT - n) return 0;
    uint8_t *q = realloc(b->data, b->size + n);
    if (!q) return 0;
    memcpy(q + b->size, p, n); b->data = q; b->size += n;
    return 1;
}

static void consume(bytes *b, size_t n) {
    b->size -= n;
    if (b->size) memmove(b->data, b->data + n, b->size);
}

static void shadow_mismatch(stream_entry *e, const char *reason, int guest_rc, int native_rc) {
    if (!e->mismatch) {
        e->mismatch = 1;
        void_log("[native-lib] MISMATCH inflate stream=%08x state=%08x version=%u %s guest=%d native=%d",
                 e->guest, e->state, e->version, reason, guest_rc, native_rc);
    }
}

static void shadow_step(stream_entry *e, const uint8_t *in, uint32_t consumed,
                        const uint8_t *out, uint32_t produced, int flush, int guest_rc) {
    int rc = Z_OK;
    size_t common;
    if (e->shadow_failed) return;
    if (!append(&e->input, in, consumed) || !append(&e->guest_output, out, produced)) goto exhausted;
    if (!e->native_end) {
        do {
            uint8_t buffer[2048];
            e->z.next_in = e->input.size ? e->input.data : Z_NULL;
            e->z.avail_in = (uInt)e->input.size;
            e->z.next_out = buffer;
            e->z.avail_out = sizeof buffer;
            uInt before = e->z.avail_in;
            rc = inflate(&e->z, flush);
            size_t used = before - e->z.avail_in, made = sizeof buffer - e->z.avail_out;
            if (!append(&e->native_output, buffer, made)) goto exhausted;
            consume(&e->input, used);
            if (rc == Z_STREAM_END) { e->native_end = 1; break; }
            if (rc != Z_OK && rc != Z_BUF_ERROR) break;
            if (!used && !made) break;
        } while (e->input.size || e->z.avail_out == 0);
    }
    common = e->native_output.size < e->guest_output.size ? e->native_output.size : e->guest_output.size;
    if (common && memcmp(e->native_output.data, e->guest_output.data, common))
        shadow_mismatch(e, "output", guest_rc, rc);
    consume(&e->native_output, common); consume(&e->guest_output, common);
    if (guest_rc == Z_STREAM_END && (!e->native_end || e->native_output.size || e->guest_output.size))
        shadow_mismatch(e, "final", guest_rc, e->native_end ? Z_STREAM_END : rc);
    else if (guest_rc < 0 && guest_rc != Z_BUF_ERROR && rc < 0 && guest_rc != rc)
        shadow_mismatch(e, "return", guest_rc, rc);
    return;
exhausted:
    e->shadow_failed = 1;
    void_log("[native-lib] inflate shadow disabled stream=%08x: memory limit", e->guest);
}

void ss_native_inflate_dispatch(uint32_t va, void (*lifted)(void), int mode) {
    uint32_t guest = ARG(0);
    uint32_t version = va < 0x01000000u ? 123 : 122;
    int is_init = va == 0x005de380u || va == 0x0197591eu;
    int is_reset = va == 0x005de320u || va == 0x019758d0u;
    int is_end = va == 0x005dfb60u || va == 0x01976bf9u;
    if (is_init) {
        int bits = (int32_t)ARG(1);
        ++init_depth; lifted(); --init_depth;
        if ((int32_t)g_eax != Z_OK || !guest) return;
        pthread_mutex_lock(&stream_lock);
        stream_entry *e = slot_for_init(guest);
        if (e) {
            memset(e, 0, sizeof *e);
            if (inflateInit2(&e->z, bits) == Z_OK) {
                e->used = 1; e->guest = guest; e->state = MEM32(guest + 0x1c);
                e->version = version; e->bits = bits;
            }
        }
        pthread_mutex_unlock(&stream_lock);
        return;
    }
    if (is_reset) {
        lifted();
        if ((int32_t)g_eax != Z_OK || !guest || init_depth) return;
        pthread_mutex_lock(&stream_lock);
        stream_entry *e = find_entry(guest, version, MEM32(guest + 0x1c));
        if (e) {
            inflateReset(&e->z);
            e->input.size = e->native_output.size = e->guest_output.size = 0;
            e->shadow_failed = e->native_end = 0;
        }
        pthread_mutex_unlock(&stream_lock);
        return;
    }
    if (is_end) {
        if (guest) {
            pthread_mutex_lock(&stream_lock);
            stream_entry *e = find_entry(guest, version, MEM32(guest + 0x1c));
            if (e) clear_entry(e);
            pthread_mutex_unlock(&stream_lock);
        }
        lifted(); return;
    }
    int flush = (int32_t)ARG(1);
    if (!guest) { lifted(); return; }
    uint32_t state = MEM32(guest + 0x1c);
    uint32_t in = MEM32(guest), avail_in = MEM32(guest + 4);
    uint32_t out = MEM32(guest + 12), avail_out = MEM32(guest + 16);
    if (mode == 2) {
        uint8_t *saved_input = NULL;
        if (in && avail_in && avail_in <= SHADOW_LIMIT &&
            (uint64_t)in + avail_in <= UINT64_C(0x100000000) && void_vm_readable(in, avail_in)) {
            saved_input = malloc(avail_in);
            if (saved_input) memcpy(saved_input, GPTR(in), avail_in);
        }
        lifted();
        int rc = (int32_t)g_eax;
        uint32_t new_in = MEM32(guest + 4), new_out = MEM32(guest + 16);
        if (new_in > avail_in || new_out > avail_out) { free(saved_input); return; }
        pthread_mutex_lock(&stream_lock);
        stream_entry *e = find_entry(guest, version, state);
        if (e && avail_in != new_in && !saved_input) {
            e->shadow_failed = 1;
            void_log("[native-lib] inflate shadow disabled stream=%08x: input snapshot unavailable", guest);
        } else if (e) {
            shadow_step(e, saved_input, avail_in - new_in,
                        out ? GPTR(out) : NULL, avail_out - new_out, flush, rc);
        }
        pthread_mutex_unlock(&stream_lock);
        free(saved_input);
        return;
    }
    pthread_mutex_lock(&stream_lock);
    stream_entry *e = find_entry(guest, version, state);
    if (!e) { pthread_mutex_unlock(&stream_lock); lifted(); return; }
    /* zlib keeps totals in the public stream. A caller may change them between
     * calls, and the guest fields wrap at 32 bits. */
    e->z.total_in = MEM32(guest + 8); e->z.total_out = MEM32(guest + 20);
    e->z.next_in = in ? GPTR(in) : Z_NULL; e->z.avail_in = avail_in;
    e->z.next_out = out ? GPTR(out) : Z_NULL; e->z.avail_out = avail_out;
    int rc = inflate(&e->z, flush);
    MEM32(guest) = in + (avail_in - e->z.avail_in);
    MEM32(guest + 4) = e->z.avail_in; MEM32(guest + 8) = (uint32_t)e->z.total_in;
    MEM32(guest + 12) = out + (avail_out - e->z.avail_out);
    MEM32(guest + 16) = e->z.avail_out; MEM32(guest + 20) = (uint32_t)e->z.total_out;
    MEM32(guest + 24) = guest_message(e->z.msg, version);
    MEM32(guest + 44) = (uint32_t)e->z.data_type; MEM32(guest + 48) = (uint32_t)e->z.adler;
    pthread_mutex_unlock(&stream_lock);
    g_eax = (uint32_t)rc; g_esp += 4;
}
