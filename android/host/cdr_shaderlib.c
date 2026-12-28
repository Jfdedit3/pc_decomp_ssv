#include "cdr_shaderlib.h"
#ifdef SS_GLES_SHADER_LIBRARY
#include "cdr_shader_library_gles.inc"      /* the same without the SPIR-V words (build_android.py) */
#else
#include "cdr_shader_library.inc"
#endif
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

static int mods = -1;
static int translates;
static int converts;
static cdr_convert_fn convert_fn;
static void *convert_user;

typedef struct {
    uint64_t key;
    uint32_t len;
    uint8_t *bytes;
    void *obj;
} cdr_cache_slot;

static cdr_cache_slot cache[64];
static int cache_n;
/* Create*Shader looks up and Release forgets from whichever guest thread runs them. */
static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER;

uint64_t cdr_fnv(const void *data, uint32_t len)
{
    uint64_t h = 0xCBF29CE484222325ull;
    const uint8_t *b = (const uint8_t *)data;
    for (uint32_t i = 0; i < len; ++i) {
        h ^= b[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

static const cdr_lib_effect *find_fnv(const void *bytes, uint32_t len)
{
    uint64_t h = cdr_fnv(bytes, len);
    for (unsigned i = 0; i < cdr_effect_count; ++i) {
        const cdr_lib_effect *e = &cdr_effects[i];
        if (e->fnv == h && e->raw_bytes == len && !memcmp(e->raw, bytes, len)) return e;
    }
    return NULL;
}

const cdr_lib_effect *cdr_effect_find(const void *bytes, uint32_t len)
{
    if (!bytes || !len) return NULL;
    const cdr_lib_effect *e = find_fnv(bytes, len);
    if (e) return e;
    if (len > 1 && ((const uint8_t *)bytes)[len - 1] == 0) return find_fnv(bytes, len - 1);
    return NULL;
}

const cdr_lib_effect *cdr_effect_by_name(const char *path_or_name)
{
    if (!path_or_name || !path_or_name[0]) return NULL;
    const char *base = path_or_name;
    for (const char *p = path_or_name; *p; ++p)
        if (*p == '\\' || *p == '/') base = p + 1;
    for (unsigned i = 0; i < cdr_effect_count; ++i)
        if (!strcmp(cdr_effects[i].name, base)) return &cdr_effects[i];
    return NULL;
}

const cdr_lib_shader *cdr_shader_find_bytecode(const void *bytes, uint32_t len)
{
    if (!bytes || !len) return NULL;
    uint64_t key = cdr_fnv(bytes, len);
    for (unsigned i = 0; i < cdr_shader_count; ++i) {
        const cdr_lib_shader *s = &cdr_shaders[i];
        if (s->bytecode_bytes == len && s->bytecode_key == key) return s;
    }
    return NULL;
}

const char *cdr_shader_variant_glsl(const cdr_lib_shader *shader, unsigned mask)
{
    if (!shader) return NULL;
    if (!mask) return shader->glsl;
    for (unsigned i = 0; i < shader->nvariants; ++i)
        if (shader->variants[i].mask == mask) return shader->variants[i].glsl;
    return NULL;
}

void cdr_shader_mods_set(int on) { mods = on ? 1 : 0; }

int cdr_shader_mods_on(void)
{
    if (mods >= 0) return mods;
    const char *e = getenv("CRASHDAY_SHADER_MODS");
    if (!e) e = getenv("PORT_OPTION_SHADER_MODS");
    return e && e[0] && e[0] != '0';
}

void cdr_convert_set(cdr_convert_fn fn, void *user)
{
    convert_fn = fn;
    convert_user = user;
}

void cdr_convert_reset(void)
{
    pthread_mutex_lock(&cache_lock);
    for (int i = 0; i < cache_n; ++i) free(cache[i].bytes);
    cache_n = 0;
    converts = 0;
    pthread_mutex_unlock(&cache_lock);
}

/* Conversion entries are weak identities. Their resource owner must remove
 * them before freeing the object, or a later identical shader hits freed RAM. */
void cdr_convert_forget(void *object)
{
    pthread_mutex_lock(&cache_lock);
    for (int i=0; i<cache_n;) {
        if (cache[i].obj != object) { ++i; continue; }
        free(cache[i].bytes);
        cache[i] = cache[--cache_n];
    }
    pthread_mutex_unlock(&cache_lock);
}

int cdr_convert_lookup(const void *bytes, uint32_t len, void **out, int *cached)
{
    if (cached) *cached = 0;
    if (out) *out = NULL;
    if (!bytes || !len) return 0;
    uint64_t key = cdr_fnv(bytes, len);
    pthread_mutex_lock(&cache_lock);
    for (int i = 0; i < cache_n; ++i) {
        if (cache[i].key == key && cache[i].len == len && !memcmp(cache[i].bytes, bytes, len)) {
            if (cached) *cached = 1;
            if (out) *out = cache[i].obj;
            pthread_mutex_unlock(&cache_lock);
            return 1;
        }
    }
    pthread_mutex_unlock(&cache_lock);
    if (!cdr_shader_mods_on() || !convert_fn) return 0;
    void *obj = convert_fn(bytes, len, convert_user);
    ++converts;
    if (!obj) return 0;
    pthread_mutex_lock(&cache_lock);
    if (cache_n < 64) {
        uint8_t *copy = (uint8_t *)malloc(len);
        if (copy) {
            memcpy(copy, bytes, len);
            cache[cache_n].key = key;
            cache[cache_n].len = len;
            cache[cache_n].bytes = copy;
            cache[cache_n].obj = obj;
            ++cache_n;
        }
    }
    pthread_mutex_unlock(&cache_lock);
    if (out) *out = obj;
    return 1;
}

int cdr_convert_calls(void) { return converts; }

void cdr_translate_add(void) { ++translates; }
int cdr_translate_count(void) { return translates; }

unsigned cdr_shader_total(void) { return cdr_shader_count; }

const cdr_lib_shader *cdr_shader_at(unsigned index)
{
    return index < cdr_shader_count ? &cdr_shaders[index] : NULL;
}

unsigned cdr_effect_total(void) { return cdr_effect_count; }

const cdr_lib_effect *cdr_effect_at(unsigned index)
{
    return index < cdr_effect_count ? &cdr_effects[index] : NULL;
}

/* D3DX GetParameterByName sees every global the passes' shaders consume.
 * float3x3 (TMSunRot) is a top-level declaration the old extractor skipped;
 * a pass can still consume a name the declaration list does not repeat. */
static const char *ctab_kind(const cdr_lib_ctab *c)
{
    if (c->regset == 3) return "sampler";
    if (c->regset == 0) return "bool";
    if (c->regset == 1) return (c->cols > 1 || c->count > 1) ? "int4" : "int";
    if (c->klass >= 2) {
        if (c->rows == 3 && c->cols == 3) return "float3x3";
        if (c->rows == 3 && c->cols == 4) return "float3x4";
        if (c->rows == 4 && c->cols == 3) return "float4x3";
        return "float4x4";
    }
    if (c->cols >= 4) return "float4";
    if (c->cols == 3) return "float3";
    if (c->cols == 2) return "float2";
    return "float";
}

static int param_name_taken(const cdr_lib_param *params, unsigned count, const char *name)
{
    if (!name) return 1;
    for (unsigned i = 0; i < count; ++i)
        if (params[i].name && !strcmp(params[i].name, name)) return 1;
    return 0;
}

static void append_shader_constants(cdr_lib_param *dst, unsigned *count, unsigned cap, int index)
{
    if (index < 0) return;
    const cdr_lib_shader *shader = cdr_shader_at((unsigned)index);
    if (!shader) return;
    for (unsigned i = 0; i < shader->nctab; ++i) {
        const char *name = shader->ctab[i].name;
        if (param_name_taken(dst, *count, name) || *count >= cap) continue;
        dst[*count].kind = ctab_kind(&shader->ctab[i]);
        dst[*count].name = name;
        ++*count;
    }
}

unsigned cdr_effect_parameters(const cdr_lib_effect *effect, cdr_lib_param **out)
{
    if (out) *out = NULL;
    if (!effect) return 0;
    unsigned cap = effect->nparams;
    for (unsigned pass = 0; pass < effect->npasses; ++pass) {
        if (effect->passes[pass].vs >= 0) {
            const cdr_lib_shader *shader = cdr_shader_at((unsigned)effect->passes[pass].vs);
            if (shader) cap += shader->nctab;
        }
        if (effect->passes[pass].ps >= 0) {
            const cdr_lib_shader *shader = cdr_shader_at((unsigned)effect->passes[pass].ps);
            if (shader) cap += shader->nctab;
        }
    }
    if (!cap) cap = 1;
    cdr_lib_param *dst = (cdr_lib_param *)calloc(cap, sizeof *dst);
    if (!dst) return 0;
    unsigned count = 0;
    for (unsigned i = 0; i < effect->nparams && count < cap; ++i) dst[count++] = effect->params[i];
    for (unsigned pass = 0; pass < effect->npasses; ++pass) {
        append_shader_constants(dst, &count, cap, effect->passes[pass].vs);
        append_shader_constants(dst, &count, cap, effect->passes[pass].ps);
    }
    if (out) *out = dst;
    return count;
}

/* Stock effects bind a texture parameter (`Texture = <CurrentFrame>` or
 * `Texture = (Diffuse)`). The constant table names the sampler, and the game
 * calls SetTexture on the texture parameter. Parentheses and angle brackets
 * are the same link. */
static const struct {
    const char *sampler;
    const char *texture;
} cdr_sampler_links[] = {
    { "DiffSampler", "Diffuse" },
    { "DiffSamplerClamp", "Diffuse" },
    { "GlossSampler", "Gloss" },
    { "EnvMapSampler", "EnvMap" },
    { "HDRFakeSampler", "HDRFakeMap" },
    { "SunMapSampler", "SunMap" },
    { "Sampler0", "CurrentFrame" },
    { "LUTSampler", "LUT" },
};

const char *cdr_sampler_texture_param(const char *sampler)
{
    if (!sampler) return NULL;
    for (unsigned i = 0; i < sizeof cdr_sampler_links / sizeof cdr_sampler_links[0]; ++i)
        if (!strcmp(sampler, cdr_sampler_links[i].sampler)) return cdr_sampler_links[i].texture;
    return NULL;
}

/* Guest texture a sampler register receives. A SetTexture on the sampler
 * parameter itself wins, including an explicit NULL. Otherwise the stock
 * texture-parameter link is used. 0 clears the device slot. */
uint32_t cdr_sampler_bind_guest(const char *sampler, uint64_t own_set, uint32_t own_guest,
    const cdr_lib_param *params, unsigned nparams, const uint64_t *value_set, const uint32_t *value_guest)
{
    const char *texture = cdr_sampler_texture_param(sampler);
    if (texture) {
        for (unsigned i = 0; i < nparams; ++i) {
            if (!params[i].name || strcmp(params[i].name, texture)) continue;
            if (value_set[i] > own_set) return value_guest[i];
            break;
        }
    }
    return own_guest;
}

