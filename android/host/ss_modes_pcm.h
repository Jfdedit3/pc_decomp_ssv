#ifndef SS_MODES_PCM_H
#define SS_MODES_PCM_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t modes_pcm_u32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* tools/build_modes_effects.py emits canonical PCM16 WAVs. Give FMOD Ex
 * writable, aligned raw samples with a 16-byte guard on each side. Its
 * 32-bit FMOD_CREATESOUNDEXINFO and the samples live in guest memory. */
static uint32_t modes_pcm_load(FILE *file, unsigned channels, uint32_t *storage, uint32_t info[28])
{
    uint8_t hdr[44];
    *storage = 0;
    memset(info, 0, 28 * sizeof *info);
    if (!file || (channels != 1 && channels != 2) ||
        fread(hdr, 1, sizeof hdr, file) != sizeof hdr ||
        memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVEfmt ", 8) ||
        modes_pcm_u32(hdr + 16) != 16 || modes_pcm_u32(hdr + 20) != (1u | (channels << 16)) ||
        modes_pcm_u32(hdr + 24) != 44100 || modes_pcm_u32(hdr + 28) != 44100 * 2 * channels ||
        modes_pcm_u32(hdr + 32) != (2 * channels | (16u << 16)) || memcmp(hdr + 36, "data", 4))
        return 0;
    uint32_t bytes = modes_pcm_u32(hdr + 40);
    if (!bytes || bytes > 16u * 44100 * channels * 2 || bytes % (channels * 2) ||
        modes_pcm_u32(hdr + 4) != bytes + 36) return 0;
    uint32_t base = void_galloc(bytes + 47);
    if (!base) return 0;
    uint32_t pcm = (base + 31u) & ~15u;
    uint8_t *dst = (uint8_t *)GPTR(pcm);
    if (fread(dst, 1, bytes, file) != bytes || fgetc(file) != EOF || ferror(file)) {
        void_gfree(base);
        return 0;
    }
    memset(dst - 16, 0, 16);
    memset(dst + bytes, 0, 16);
    *storage = base;
    info[0] = 112;
    info[1] = bytes;
    info[3] = channels;
    info[4] = 44100;
    info[5] = 2;  /* FMOD_SOUND_FORMAT_PCM16 */
    return pcm;
}

#endif
