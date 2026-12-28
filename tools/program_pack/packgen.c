/* packgen LIST OUTDIR: LIST lines "vsfile psfile mask alpha srgb"; writes the final texts as program dumps (SSPROG1).
 * The text functions are the host's own, cut out of android/host by generate.py (texts.inc). */
#include <ctype.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mojoshader.h"
#include "cdr_shaderlib.h"
#define strdup _strdup
#define FOURCC(a,b,c,d) ((uint32_t)(a)|(uint32_t)(b)<<8|(uint32_t)(c)<<16|(uint32_t)(d)<<24)
#define VLOG(...) ((void)0)
typedef struct d3d_shader { int pixel; uint8_t *bytecode; uint32_t size; const MOJOSHADER_parseData *parse; uint8_t *parse_code; uint32_t parse_size; char *source; const cdr_lib_shader *lib; uint64_t key; } d3d_shader;
static void void_fatal(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); fputc('\n', stderr); exit(2); }
void void_log(const char *f, ...) { (void)f; }
char *cdr_insert_before(const char *src, const char *anchor, const char *text);
char *cdr_patch_source(const char *original, int pixel, int major);
char *alpha_test_source(const char *src, int mode);
/* gles-fade, gles-blur, gles-light-sun, gles-light-swap: the host makes these variants from the text of the record, the pack holds only the game's shader. */
static char *srgb_flat_source(const char *source, uint32_t key) { (void)source; (void)key; return NULL; }
static char *fade_source(const char *source) { return strdup(source); }
static char *blur_source(const char *source) { return strdup(source); }
static char *sun_source(const char *source) { return strdup(source); }
static char *depth_left_source(const char *source, uint32_t which) { (void)which; return strdup(source); }
#include "d3d9_boa.inc"
#include "texts.inc"
static d3d_shader *load(const char *path)
{
    FILE *f = fopen(path, "rb"); if (!f) void_fatal("open %s", path);
    d3d_shader *s = calloc(1, sizeof *s); s->bytecode = malloc(1 << 20); s->size = (uint32_t)fread(s->bytecode, 1, 1 << 20, f); fclose(f);
    s->pixel = s->bytecode[2] == 0xff && s->bytecode[3] == 0xff;
    s->key = shader_normal_key(s->bytecode, s->size);
    s->lib = cdr_shader_find_bytecode(s->bytecode, s->size);
    if (s->lib && s->lib->pixel == s->pixel) { s->source = (char *)s->lib->glsl; return s; }
    s->lib = NULL;
    s->parse = MOJOSHADER_parse(MOJOSHADER_PROFILE_GLSLES3, "main", s->bytecode, s->size, NULL, 0, NULL, 0, NULL, NULL, NULL);
    if (s->parse && s->parse->error_count && strstr(s->parse->errors[0].error, "without a CTAB")) {
        uint32_t n; uint8_t *patched = with_synthetic_ctab(s->bytecode, s->size, s->pixel, &n);
        s->parse = MOJOSHADER_parse(MOJOSHADER_PROFILE_GLSLES3, "main", patched, n, NULL, 0, NULL, 0, NULL, NULL, NULL);
        s->parse_code = patched; s->parse_size = n;
    }
    if (!s->parse || s->parse->error_count) { fprintf(stderr, "parse %s\n", path); return NULL; }
    s->source = cdr_patch_source(s->parse->output, s->pixel, s->parse->major_ver);
    return s;
}
int main(int argc, char **argv)
{
    static struct { char *name; d3d_shader *s; } seen[8192]; int count = 0;
    char a[2][600], path[700]; unsigned mask, srgb, n = 0; int alpha;
    FILE *list = fopen(argv[1], "r"); if (argc < 3 || !list) return 1;
    while (fscanf(list, "%599s %599s %x %d %x", a[0], a[1], &mask, &alpha, &srgb) == 5) {
        d3d_shader *s[2];
        for (int k = 0; k < 2; ++k) {
            int i = 0; while (i < count && strcmp(seen[i].name, a[k])) ++i;
            if (i == count) { seen[count].name = strdup(a[k]); seen[count++].s = load(a[k]); }
            s[k] = seen[i].s;
        }
        if (!s[0] || !s[1]) continue;
        char *vt, *pt;
        if (!program_texts(s[0], s[1], mask, alpha, srgb, &vt, &pt)) { fprintf(stderr, "no text %s\n", a[0]); continue; }
        const char *v = vt ? vt : s[0]->source, *p = pt ? pt : s[1]->source;
        snprintf(path, sizeof path, "%s/%06u.txt", argv[2], n);
        FILE *f = fopen(path, "wb");
        int attrs = s[0]->lib ? (int)s[0]->lib->nattr : s[0]->parse->attribute_count; if (attrs > 16) attrs = 16;
        fprintf(f, "SSPROG1\norder %u\nframe 0\nvs %016llx\nps %016llx\nmask %x\nalpha %d\nsrgb %x\nattr %d\n", n, (unsigned long long)s[0]->key, (unsigned long long)s[1]->key, mask, alpha, srgb, attrs);
        for (int i = 0; i < attrs; ++i)
            if (s[0]->lib) fprintf(f, "%d %d %s\n", s[0]->lib->attr[i].usage, s[0]->lib->attr[i].index, s[0]->lib->attr[i].name);
            else fprintf(f, "%d %d %s\n", s[0]->parse->attributes[i].usage, s[0]->parse->attributes[i].index, s[0]->parse->attributes[i].name);
        fprintf(f, "text %zu %zu\n", strlen(v), strlen(p)); fputs(v, f); fputs(p, f); fclose(f);
        free(vt); free(pt); ++n;
    }
    printf("%u programs, %d shaders\n", n, count);
    return 0;
}
