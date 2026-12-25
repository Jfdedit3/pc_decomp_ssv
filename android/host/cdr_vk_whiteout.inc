/* Diagnostic only: a sparse final-scene probe, retired by the ordinary slot
 * fence. No additional submission, fence wait, or guest read is introduced.
 * This detects candidates, not a diagnosis: sky, flashes and menus can be white. */
#define WHITE_HISTORY 8
#define WHITE_DRAWS 96
static FILE *white_trace_file;
static size_t white_trace_bytes;
static int white_trace_opened;

static void white_close(void)
{
    if (white_trace_file) fclose(white_trace_file);
    white_trace_file = NULL;
}

static void white_log(const char *format, ...)
{
    char line[2048];
    va_list ap;va_start(ap,format);vsnprintf(line,sizeof line,format,ap);va_end(ap);
    void_log("%s",line);
    if (!white_trace_opened) {
        char path[1200];
        snprintf(path,sizeof path,"%s/p3h-whiteout-trace.log",void_data_dir());
        white_trace_file=fopen(path,"wb");white_trace_opened=1;
    }
    size_t n=strlen(line);
    if (white_trace_file && white_trace_bytes+n+1 <= 32u*1024u*1024u) {
        fwrite(line,1,n,white_trace_file);fputc('\n',white_trace_file);white_trace_bytes+=n+1;
    }
}
typedef struct {
    uint64_t vs, ps;
    uint32_t target, format, depth, width, height, index;
    uint32_t sampler[20], srgb[20], rs[8];
    uint32_t viewport[4], scissor[4], reg[224], registers, registers_omitted;
    float constants[224][4];
} white_draw_t;
static struct {
    uint32_t frame, draws, kept, omitted;
    white_draw_t draw[WHITE_DRAWS];
    uint8_t rgb[256][4];
    float hdr[291][4];
    uint32_t hdr_serial, hdr_count, hdr_nonfinite;
    float hdr_min, hdr_max;
    unsigned white, retired;
    struct {
        uint32_t serial, format, n, nonfinite;
        uint64_t shader;
        float lo, hi, data[256][4];
    } part[64];
    unsigned parts, parts_omitted;
} white_history[WHITE_HISTORY];
static unsigned white_triggers, white_last_fraction;
static unsigned white_probe_lines;
static int white_armed;
static uint32_t white_post_frame;

static void attribution_log(const char *format, ...)
{
    char line[1536];va_list ap;
    va_start(ap,format);vsnprintf(line,sizeof line,format,ap);va_end(ap);
    if (whiteout_enabled && white_armed) white_log("%s",line);
    else void_log("%s",line);
}

static void white_reset(void)
{
    white_close();white_trace_opened=0;white_trace_bytes=0;
    if (!whiteout_enabled) return;
    memset(white_history, 0, sizeof white_history);
    white_triggers = white_last_fraction = 0;
    white_probe_lines = 0;
    white_armed = 0; white_post_frame = 0;
}

static void white_hdr(vimg *im, uint32_t w, uint32_t h, const float *data, uint32_t pitch)
{
    if (!whiteout_enabled || (uint64_t)w * h > 291 || !w || !h) return;
    unsigned n = vk_frame % WHITE_HISTORY;
    if (white_history[n].frame != vk_frame) {
        memset(&white_history[n], 0, sizeof white_history[n]);
        white_history[n].frame = vk_frame;
    }
    white_history[n].hdr_serial = im->serial;
    white_history[n].hdr_count = w * h;
    white_history[n].hdr_nonfinite = 0;
    float lo = INFINITY, hi = -INFINITY;
    for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < w; ++x) {
        const float *p = data + (size_t)y * pitch + x * 4;
        memcpy(white_history[n].hdr[y*w+x], p, 4*sizeof(float));
        for (unsigned c = 0; c < 4; ++c) {
            if (!isfinite(p[c])) ++white_history[n].hdr_nonfinite;
            else { if (p[c] < lo) lo = p[c]; if (p[c] > hi) hi = p[c]; }
        }
    }
    white_history[n].hdr_min = lo; white_history[n].hdr_max = hi;
}

static void white_record_draw(d3d_device *d, vimg *target, vimg *depth,
    const cdr_lib_shader *vs, const cdr_lib_shader *ps, uint32_t primitives)
{
    if (!whiteout_enabled) return;
    unsigned h = vk_frame % WHITE_HISTORY;
    if (white_history[h].frame != vk_frame) {
        memset(&white_history[h], 0, sizeof white_history[h]);
        white_history[h].frame = vk_frame;
    }
    unsigned index = ++white_history[h].draws;
    /* Retain postprocessing and small exposure targets, with explicit loss
     * accounting. Do not copy all geometry's constants each frame. */
    if (primitives > 2 && (uint64_t)target->w * target->h > 1024) return;
    if (white_history[h].kept == WHITE_DRAWS) { ++white_history[h].omitted; return; }
    white_draw_t *r = &white_history[h].draw[white_history[h].kept++];
    r->vs = vs ? vs->bytecode_key : 0;
    r->ps = ps ? ps->bytecode_key : 0;
    r->target = target->serial; r->format = target->format;
    r->depth = depth ? depth->serial : 0;
    r->width = target->w; r->height = target->h; r->index = index;
    static const unsigned states[8] = { 7, 14, 19, 20, 27, 52, 168, 194 };
    for (unsigned i = 0; i < 20; ++i) {
        vimg *im = img_find(d->st.textures[i]);
        r->sampler[i] = im ? im->serial : 0;
        r->srgb[i] = d->st.ss[i][11];
        if (i < 8) r->rs[i] = d->st.rs[states[i]];
    }
    memcpy(r->viewport, d->st.viewport, sizeof r->viewport);
    memcpy(r->scissor, d->st.scissor, sizeof r->scissor);
    uint8_t seen[224] = {0};
    if (ps) for (unsigned i = 0; i < ps->nuni; ++i) {
        const cdr_lib_uni *u = &ps->uni[i];
        if (u->constant || u->type != MOJOSHADER_UNIFORM_FLOAT) continue;
        int count = u->count ? u->count : 1;
        for (int j = 0; j < count; ++j) {
            int reg = u->reg + j;
            if (reg < 0 || reg >= 224 || seen[reg]) continue;
            seen[reg] = 1;
            if (r->registers == 224) { ++r->registers_omitted; continue; }
            unsigned k = r->registers++;
            r->reg[k] = (uint32_t)reg;
            memcpy(r->constants[k], d->st.ps_f[reg], sizeof r->constants[k]);
        }
    }
}

static void white_dump(uint32_t frame)
{
    for (unsigned age = 3; age; --age) {
        uint32_t f = frame - age + 1;
        unsigned h = f % WHITE_HISTORY;
        if (white_history[h].frame != f) continue;
        white_log("[vk-white] history producer=%u draws=%u kept=%u omitted=%u retired=%u white=%u/256",
            f, white_history[h].draws, white_history[h].kept, white_history[h].omitted,
            white_history[h].retired, white_history[h].white);
        if (white_history[h].retired) for (unsigned row = 0; row < 16; ++row) {
            char hex[129];
            static const char digits[] = "0123456789abcdef";
            const uint8_t *p = &white_history[h].rgb[row*16][0];
            for (unsigned i = 0; i < 64; ++i) {
                hex[i*2] = digits[p[i] >> 4]; hex[i*2+1] = digits[p[i] & 15];
            }
            hex[128] = 0;
            white_log("[vk-white] grid producer=%u row=%u rgba_or_bgra=%s", f,row,hex);
        }
        for (unsigned j = 0; j < white_history[h].parts; ++j) {
            white_log("[vk-white] intermediate producer=%u part=%u serial=%u format=%u shader=%016llx n=%u min=%a max=%a nonfinite=%u omitted=%u",
                f,j,white_history[h].part[j].serial,white_history[h].part[j].format,
                (unsigned long long)white_history[h].part[j].shader,white_history[h].part[j].n,
                white_history[h].part[j].lo,white_history[h].part[j].hi,
                white_history[h].part[j].nonfinite,white_history[h].parts_omitted);
            for (unsigned k = 0; k < white_history[h].part[j].n; ++k) {
                const float *v = white_history[h].part[j].data[k];
                white_log("[vk-white] intermediate producer=%u part=%u texel=%u rgba=%a,%a,%a,%a",f,j,k,v[0],v[1],v[2],v[3]);
            }
        }
        white_log("[vk-white] hdr producer=%u serial=%u texels=%u min=%a max=%a nonfinite=%u",
            f, white_history[h].hdr_serial, white_history[h].hdr_count,
            white_history[h].hdr_min, white_history[h].hdr_max, white_history[h].hdr_nonfinite);
        for (unsigned j = 0; j < white_history[h].hdr_count; ++j) {
            const float *v = white_history[h].hdr[j];
            white_log("[vk-white] hdr producer=%u texel=%u rgba=%a,%a,%a,%a", f,j,v[0],v[1],v[2],v[3]);
        }
        for (unsigned j = 0; j < white_history[h].kept; ++j) {
            white_draw_t *r = &white_history[h].draw[j];
            white_log("[vk-white] producer=%u draw=%u target=%u format=%u extent=%ux%u depth=%u vs=%016llx ps=%016llx rs=%u,%u,%u,%u,%u,%u,%u,%u",
                f, r->index, r->target, r->format, r->width, r->height, r->depth,
                (unsigned long long)r->vs, (unsigned long long)r->ps,
                r->rs[0],r->rs[1],r->rs[2],r->rs[3],r->rs[4],r->rs[5],r->rs[6],r->rs[7]);
            white_log("[vk-white] producer=%u draw=%u viewport=%u,%u,%u,%u scissor=%u,%u,%u,%u omitted_regs=%u",
                f,r->index,r->viewport[0],r->viewport[1],r->viewport[2],r->viewport[3],
                r->scissor[0],r->scissor[1],r->scissor[2],r->scissor[3],r->registers_omitted);
            for (unsigned k = 0; k < 20; ++k)
                white_log("[vk-white] producer=%u draw=%u slot=%u serial=%u srgb=%u", f,r->index,k,r->sampler[k],r->srgb[k]);
            for (unsigned k = 0; k < r->registers; ++k)
                white_log("[vk-white] producer=%u draw=%u c%u=%a,%a,%a,%a",f,r->index,r->reg[k],
                    r->constants[k][0],r->constants[k][1],r->constants[k][2],r->constants[k][3]);
        }
    }
    if (white_trace_file) fflush(white_trace_file);
}

static void white_poll(slot_t *s)
{
    for (unsigned i = 0; i < s->white_part_n; ++i) {
        unsigned h = s->white_part[i].frame % WHITE_HISTORY;
        if (white_history[h].frame != s->white_part[i].frame) continue;
        if (white_history[h].parts == 64) { ++white_history[h].parts_omitted; continue; }
        unsigned j = white_history[h].parts++;
        white_history[h].part[j].serial = s->white_part[i].serial;
        white_history[h].part[j].format = s->white_part[i].format;
        white_history[h].part[j].shader = s->white_part[i].shader;
        white_history[h].part[j].n = s->white_part[i].n;
        float lo = INFINITY, hi = -INFINITY;
        unsigned nonfinite = 0;
        unsigned bpp = texel_bytes(s->white_part[i].format);
        for (unsigned k = 0; k < s->white_part[i].n; ++k) {
            float *v = white_history[h].part[j].data[k];
            if (!readback_texel(s->white_part[i].format, s->stg_map+s->white_part[i].off+k*bpp,
                s->white_part[i].swizzle, v)) continue;
            for (unsigned c = 0; c < 4; ++c) {
                if (!isfinite(v[c])) ++nonfinite;
                else { if (v[c] < lo) lo=v[c]; if (v[c]>hi) hi=v[c]; }
            }
        }
        white_history[h].part[j].lo=lo;white_history[h].part[j].hi=hi;
        white_history[h].part[j].nonfinite=nonfinite;
    }
    s->white_part_n = 0;
    if (!s->white_pending) return;
    uint32_t frame = s->white_frame;
    uint8_t *p = s->stg_map + s->white_off;
    unsigned white = 0;
    for (unsigned i = 0; i < 256; ++i)
        white += p[i*4] >= 245 && p[i*4+1] >= 245 && p[i*4+2] >= 245;
    unsigned h = frame % WHITE_HISTORY;
    if (white_history[h].frame == frame) {
        memcpy(white_history[h].rgb, p, sizeof white_history[h].rgb);
        white_history[h].white = white;
        white_history[h].retired = 1;
    }
    /* Ignore tiny flashes. At most four detailed events per launch. */
    char trigger_path[1200];
    snprintf(trigger_path, sizeof trigger_path, "%s/vk-whiteout-trigger", void_data_dir());
    int external = access(trigger_path, F_OK) == 0;
    if (external) unlink(trigger_path); /* Owned one-shot diagnostic request. */
    int trigger = (external || (white >= 64 && white > white_last_fraction + 32)) && white_triggers < 4 && !white_post_frame;
    if (trigger || white_probe_lines++ < 6000)
        white_log("[vk-white] probe producer=%u completion=%u serial=%u white=%u/256 previous=%u trigger=%d external=%d",
            frame, vk_frame, s->white_serial, white, white_last_fraction, trigger, external);
    if (trigger) { ++white_triggers; white_dump(frame); white_post_frame = frame + 2; }
    else if (white_post_frame && frame >= white_post_frame) {
        white_dump(frame); white_post_frame = 0;
    }
    white_last_fraction = white;
    s->white_pending = 0;
}

static void white_intermediate(vimg *im)
{
    if (!whiteout_enabled || !white_armed || !im || !im->white_postprocess || im->samples != 1 ||
        im->levels != 1 || !(im->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        (im->format != VK_FORMAT_R8G8B8A8_UNORM && im->format != VK_FORMAT_B8G8R8A8_UNORM &&
         im->format != VK_FORMAT_R16G16B16A16_SFLOAT && im->format != VK_FORMAT_R32_SFLOAT)) return;
    slot_t *s=&slots[cur_slot];
    if (s->white_part_n==32) return;
    uint32_t n=im->w==16 && im->h==16 ? 256 : 64;
    unsigned bpp=texel_bytes(im->format);
    VkDeviceSize off;
    if (!bump(2,n*bpp,256,&off)) return;
    VkBufferImageCopy copy[256];memset(copy,0,sizeof copy);
    for (unsigned i=0;i<n;++i) {
        copy[i].bufferOffset=off+i*bpp;
        copy[i].imageSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy[i].imageOffset.x=n==256 ? i%16 : im->w*(10+(i%8)*11)/100;
        copy[i].imageOffset.y=n==256 ? i/16 : im->h*(10+(i/8)*11)/100;
        copy[i].imageExtent=(VkExtent3D){1,1,1};
    }
    VkImageLayout old=im->layout;
    barrier_img(im,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    V.vkCmdCopyImageToBuffer(cur_cb,im->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s->stg,n,copy);
    barrier_img(im,old);
    unsigned i=s->white_part_n++;
    s->white_part[i].off=off;s->white_part[i].frame=vk_frame;s->white_part[i].serial=im->serial;
    s->white_part[i].format=im->format;s->white_part[i].shader=im->white_shader;
    s->white_part[i].swizzle=im->swizzle;s->white_part[i].n=n;
    mark();
}

static void white_probe(vimg *im, VkImage image, VkImageLayout *layout)
{
    if (!whiteout_enabled || !im || im->w < 16 || im->h < 16 ||
        !(im->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        (im->format != VK_FORMAT_R8G8B8A8_UNORM && im->format != VK_FORMAT_B8G8R8A8_UNORM)) return;
    if (!white_armed) {
        char path[1200];
        snprintf(path, sizeof path, "%s/vk-whiteout-arm", void_data_dir());
        if (access(path, F_OK) != 0) return;
        white_armed = 1;
        attribution_lines = 0;
        memset(&attribution, 0, sizeof attribution);
        white_log("[vk-white] armed producer=%u", vk_frame);
    }
    slot_t *s = &slots[cur_slot];
    if (s->white_pending) return;
    VkDeviceSize off;
    if (!bump(2, 1024, 256, &off)) return; /* Never submit just for a probe. */
    VkBufferImageCopy copy[256];
    memset(copy, 0, sizeof copy);
    for (unsigned i = 0; i < 256; ++i) {
        copy[i].bufferOffset = off + i * 4;
        copy[i].imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        /* Central scene region, away from most sky and edge HUD. */
        copy[i].imageOffset.x = (int32_t)(im->w * (20 + (i % 16) * 4) / 100);
        copy[i].imageOffset.y = (int32_t)(im->h * (40 + (i / 16) * 3) / 100);
        copy[i].imageExtent = (VkExtent3D){1,1,1};
    }
    barrier_image(image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
    V.vkCmdCopyImageToBuffer(cur_cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->stg, 256, copy);
    barrier_image(image, layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
    s->white_off = off; s->white_frame = vk_frame; s->white_serial = im->serial; s->white_pending = 1;
    mark();
}
