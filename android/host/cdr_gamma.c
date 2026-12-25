/* Gamma helpers copied from Crashday cdr_shaderlib.c. */
#include "cdr_shaderlib.h"
#include <stddef.h>
#include <string.h>
/* PS_GammCorrection replaces RGB with a 256x16 LUT. A null scene or a null LUT
 * presents black. Only those two unbound slots of that entry take the fallback. */
int cdr_gamma_unbound_slot(const char *entry, int slot, int bound)
{
    if (bound || !entry || (slot != 0 && slot != 1)) return 0;
    return !strcmp(entry, "PS_GammCorrection");
}

int cdr_gamma_shader_unbound(const cdr_lib_shader *shader, int slot, int bound)
{
    return cdr_gamma_unbound_slot(shader ? shader->entry : NULL, slot, bound);
}

/* A full-frame colour StretchRect into a texture is the gamma scene source.
 * Depth, a partial rect, or a size change is not. */
int cdr_gamma_frame_blit(int src_depth, int dst_depth, int has_container,
    unsigned sw, unsigned sh, unsigned dw, unsigned dh,
    unsigned sx0, unsigned sy0, unsigned sx1, unsigned sy1,
    unsigned dx0, unsigned dy0, unsigned dx1, unsigned dy1)
{
    if (src_depth || dst_depth || !has_container) return 0;
    if (!sw || !sh || sw != dw || sh != dh) return 0;
    if (sx0 || sy0 || dx0 || dy0) return 0;
    if (sx1 != sw || sy1 != sh || dx1 != dw || dy1 != dh) return 0;
    return 1;
}

/* 16^3 identity LUT packed as 16 slices of 16 texels. r = x & 15, b = x >> 4,
 * g = y. The shader's texel-center UV and its own slice lerp need nearest. */
void cdr_gamma_identity_lut(uint8_t *rgba, unsigned width, unsigned height)
{
    if (!rgba || !width || !height) return;
    for (unsigned y = 0; y < height; ++y) {
        unsigned g = y > 15u ? 15u : y;
        for (unsigned x = 0; x < width; ++x) {
            unsigned r = x & 15u;
            unsigned b = x >> 4;
            if (b > 15u) b = 15u;
            uint8_t *p = rgba + ((size_t)y * width + x) * 4u;
            p[0] = (uint8_t)((r * 255u) / 15u);
            p[1] = (uint8_t)((g * 255u) / 15u);
            p[2] = (uint8_t)((b * 255u) / 15u);
            p[3] = 255;
        }
    }
}
