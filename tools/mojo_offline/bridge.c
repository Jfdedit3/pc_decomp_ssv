#include "mojoshader.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#define FOURCC(a,b,c,d) ((uint32_t)(a)|((uint32_t)(b)<<8)|((uint32_t)(c)<<16)|((uint32_t)(d)<<24))
#include "synthetic_ctab.inc"
char *cdr_patch_source(const char *, int, int);
static const MOJOSHADER_parseData *pd;
static char *source;
static unsigned color_mask;
__declspec(dllexport) void set_color_mask(unsigned mask) { color_mask = mask; }
__declspec(dllexport) const char *translate(const unsigned char *bytes, unsigned size, int pixel) {
    MOJOSHADER_swizzle swiz[16];
    unsigned nswiz = 0;
    for (unsigned i=0; i<16; ++i) if (color_mask & (1u<<i)) {
        MOJOSHADER_swizzle *s=&swiz[nswiz++];
        s->usage=MOJOSHADER_USAGE_COLOR; s->index=i;
        s->swizzles[0]=2; s->swizzles[1]=1; s->swizzles[2]=0; s->swizzles[3]=3;
    }
    free(source); source = NULL;
    if (pd) MOJOSHADER_freeParseData(pd);
    pd = MOJOSHADER_parse(MOJOSHADER_PROFILE_GLSLES3, "main", bytes, size, swiz, nswiz, NULL, 0, NULL, NULL, NULL);
    if (pd && pd->error_count && strstr(pd->errors[0].error, "without a CTAB")) {
        uint32_t patched_size;
        unsigned char *patched = with_synthetic_ctab(bytes, size, pixel, &patched_size);
        MOJOSHADER_freeParseData(pd);
        pd = MOJOSHADER_parse(MOJOSHADER_PROFILE_GLSLES3, "main", patched, patched_size, swiz, nswiz, NULL, 0, NULL, NULL, NULL);
        free(patched);
    }
    if (pd && !pd->error_count) source = cdr_patch_source(pd->output, pixel, pd->major_ver);
    return source;
}
__declspec(dllexport) int errors(void) { return pd ? pd->error_count : -1; }
__declspec(dllexport) const char *error_text(int i) { return pd->errors[i].error; }
__declspec(dllexport) int error_position(int i) { return pd->errors[i].error_position; }
/* Reflection consumed by tools/build_shaderlib.py immediately after translate. */
__declspec(dllexport) const char *reflection(void) {
    static char text[65536];
    int n = 0;
    for (int i=0; i<pd->attribute_count; ++i) {
        const MOJOSHADER_attribute *a=&pd->attributes[i];
        n += snprintf(text+n,sizeof(text)-n,"A %d %d %s\n",a->usage,a->index,a->name);
    }
    for (int i=0; i<pd->sampler_count; ++i) {
        const MOJOSHADER_sampler *s=&pd->samplers[i];
        n += snprintf(text+n,sizeof(text)-n,"S %d %d %s\n",s->index,s->type,s->name);
    }
    for (int i=0; i<pd->uniform_count; ++i) {
        const MOJOSHADER_uniform *u=&pd->uniforms[i];
        n += snprintf(text+n,sizeof(text)-n,"U %d %d %d %d %s\n",u->type,u->index,u->array_count,u->constant,u->name);
    }
    text[n]=0;
    return text;
}
