/* D3D9 output locations remain stable even when an intermediate RT is NULL.
 * Keep the single-target tile experiments out of this general MRT path. */
static uint32_t mrt_count(const VkFormat formats[4])
{
    for (uint32_t i = 4; i; --i) if (formats[i - 1]) return i;
    return 0;
}

static uint32_t mrt_images(const d3d_surface *rt, vimg *color, vimg *out[4], VkFormat formats[4], int srgb)
{
    out[0] = color;
    d3d_device *d = rt ? rt->dev : NULL;
#ifdef VOID_D3D9_THREAD_INC
    /* Surfaces retain their creating device. Recorded draws/clears consume
     * the render mirror, never that guest device's newer target bindings. */
    if (d && d3d_rt_threaded()) d = d3d_rt_device();
#endif
    for (unsigned i = 1; i < 4; ++i)
        out[i] = d && d3d_gl_ui_target(d, d->rt[0]) == rt ? image_of_surface(d->rt[i]) : NULL;
    for (unsigned i = 0; i < 4; ++i) formats[i] = out[i] ? (srgb && i == 0 ? srgb_format(out[i]->format) : out[i]->format) : VK_FORMAT_UNDEFINED;
    return mrt_count(formats);
}

static VkRenderPass mrt_render_pass(const VkFormat formats[4], VkFormat depth, uint32_t samples, int readonly)
{
    uint32_t count = mrt_count(formats);
    if (count <= 1 && !readonly) return render_pass(formats[0], depth, samples, 0);
    for (unsigned i = 0; i < RP_N; ++i)
        if (rps[i].rp && rps[i].color == formats[0] && rps[i].depth == depth &&
            rps[i].samples == samples && !rps[i].clears && !rps[i].msrtss && rps[i].depth_readonly == (uint32_t)readonly &&
            !memcmp(rps[i].mrt, formats + 1, sizeof rps[i].mrt)) return rps[i].rp;
    VkAttachmentDescription at[9] = {0};
    VkAttachmentReference colors[4], resolves[4], ds;
    uint32_t n = 0;
    VkSampleCountFlagBits sc = samples == 4 ? VK_SAMPLE_COUNT_4_BIT :
        samples == 2 ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT;
    for (unsigned i = 0; i < count; ++i) {
        colors[i] = (VkAttachmentReference){VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        resolves[i] = colors[i];
        if (!formats[i]) continue;
        colors[i].attachment = n;
        at[n++] = (VkAttachmentDescription){ .format = formats[i], .samples = sc,
            .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    }
    VkImageLayout depth_layout = readonly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if (depth) {
        ds = (VkAttachmentReference){n, depth_layout};
        at[n++] = (VkAttachmentDescription){ .format = depth, .samples = sc,
            .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
            .initialLayout = depth_layout,
            .finalLayout = depth_layout };
    }
    if (samples > 1) for (unsigned i = 0; i < count; ++i) {
        if (!formats[i]) continue;
        resolves[i].attachment = n;
        at[n++] = (VkAttachmentDescription){ .format = formats[i], .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    }
    VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = count, .pColorAttachments = colors,
        .pResolveAttachments = samples > 1 ? resolves : NULL, .pDepthStencilAttachment = depth ? &ds : NULL };
    VkSubpassDependency deps[2] = {
        { .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
          .srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, .dstStageMask = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
          .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
          .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT },
        { .srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
          .srcStageMask = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, .dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
          .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
          .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT }
    };
    VkRenderPassCreateInfo info = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = n, .pAttachments = at, .subpassCount = 1, .pSubpasses = &sub,
        .dependencyCount = 2, .pDependencies = deps };
    VkRenderPass rp = VK_NULL_HANDLE;
    render_pass_result = V.vkCreateRenderPass(device, &info, NULL, &rp);
    if (render_pass_result != VK_SUCCESS) return VK_NULL_HANDLE;
    for (unsigned i = 0; i < RP_N; ++i) if (!rps[i].rp) {
        rps[i] = (rp_t){ .color = formats[0], .depth = depth, .samples = samples, .rp = rp, .depth_readonly = readonly };
        memcpy(rps[i].mrt, formats + 1, sizeof rps[i].mrt);
        return rp;
    }
    /* No unowned render passes when the bounded cache is exhausted. */
    V.vkDestroyRenderPass(device, rp, NULL);
    return VK_NULL_HANDLE;
}

static int begin_mrt(const d3d_surface *rt, vimg *images_rt[4], const VkFormat formats[4], vimg *depth)
{
    d3d_device *d = rt ? rt->dev : NULL;
    if (d && d3d_rt_threaded()) d = d3d_rt_device();
    uint32_t count = mrt_count(formats), samples = images_rt[0]->samples;
    VkImageView views[9] = {0}, extras[6] = {0};
    uint32_t n = 0, w = UINT32_MAX, h = UINT32_MAX;
    for (unsigned i = 0; i < count; ++i) {
        vimg *im = images_rt[i];
        if (!im) continue;
        if (im->samples != samples || im->msrtss) return 0;
        const d3d_surface *surface = i && d ? d->rt[i] : rt;
        unsigned level = surface && surface->container ? surface->level : 0;
        unsigned face = surface && surface->container ? surface->face : 0;
        if (formats[i] != im->format) {
            if (!im->srgb_face[face][level]) im->srgb_face[face][level] = make_view(im->image, formats[i],
                VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, level, 1, face, 1, (VkComponentMapping){0});
            views[n++] = im->srgb_face[face][level];
        } else views[n++] = level_view(im, face, level);
        if (!views[n - 1]) return 0;
        if (i) extras[i - 1] = views[n - 1];
        uint32_t iw = im->w >> level, ih = im->h >> level;
        if (!iw) iw = 1;
        if (!ih) ih = 1;
        if (iw < w) w = iw;
        if (ih < h) h = ih;
    }
    VkImageView dv = depth ? level_view(depth, 0, 0) : VK_NULL_HANDLE;
    if (depth) {
        if (!dv || depth->samples != samples || depth->msrtss) return 0;
        views[n++] = dv;
        if (depth->w < w) w = depth->w;
        if (depth->h < h) h = depth->h;
    }
    if (samples > 1) for (unsigned i = 0; i < count; ++i) if (images_rt[i]) {
        if (!images_rt[i]->resolve_target) return 0;
        vimg *im = images_rt[i];
        if (formats[i] != im->format) {
            if (!im->srgb_target) im->srgb_target = make_view(im->resolve, formats[i], VK_IMAGE_VIEW_TYPE_2D,
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, (VkComponentMapping){0});
            if (!im->srgb_target) return 0;
            views[n++] = im->srgb_target;
        } else views[n++] = im->resolve_target;
        if (i) extras[i + 2] = views[n - 1];
    }
    VkImageView resolve0 = VK_NULL_HANDLE;
    if (samples > 1) resolve0 = formats[0] != images_rt[0]->format ? images_rt[0]->srgb_target : images_rt[0]->resolve_target;
    /* Packed framebuffer views alone lose the output slot of an attachment:
     * moving the same image from RT1 to RT2 must change the active subpass. */
    VkRenderPass rp = mrt_render_pass(formats, depth ? depth->format : VK_FORMAT_UNDEFINED, samples, depth && depth->sample_readonly);
    if (!rp) return 0;
    if (pass_open && pass_mrt && pass_mrt_rp == rp && !memcmp(pass_mrt_views, views, sizeof views)) return 1;
    end_pass();
    if (!ensure_cb()) return 0;
    VkFramebuffer fb = VK_NULL_HANDLE;
    for (unsigned i = 0; i < FB_N; ++i)
        if (fbs[i].fb && fbs[i].rp == rp && fbs[i].color == views[0] && fbs[i].depth == dv &&
            fbs[i].w == w && fbs[i].h == h && !memcmp(fbs[i].extra, extras, sizeof extras) &&
            fbs[i].resolve == resolve0) { fb = fbs[i].fb; break; }
    if (!fb) {
        VkFramebufferCreateInfo info = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = rp, .attachmentCount = n, .pAttachments = views, .width = w, .height = h, .layers = 1 };
        if (V.vkCreateFramebuffer(device, &info, NULL, &fb) != VK_SUCCESS) return 0;
        fb_t *slot = &fbs[fb_clock++ % FB_N];
        if (slot->fb) retire_hold_fb(slot->fb);
        *slot = (fb_t){ .rp = rp, .color = views[0], .depth = dv, .resolve = resolve0,
            .w = w, .h = h, .fb = fb };
        memcpy(slot->extra, extras, sizeof extras);
    }
    for (unsigned i = 0; i < count; ++i) if (images_rt[i]) {
        vimg *im = images_rt[i];
        im->no_discard = 1;
        barrier_img(im, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        if (samples > 1) {
            barrier_image(im->resolve, &im->rlayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
            im->resolved = 1;
        }
    }
    if (depth) { depth->no_discard = 1; barrier_img(depth, depth->sample_readonly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL); }
    VkRenderPassBeginInfo info = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {w, h}} };
    scene_dynamic_valid = 0;
    gpu_pass_begin(cur_cb, gpu_ui_phase ? GPU_PASS_UI : GPU_PASS_SCENE);
    counted_begin_pass(cur_cb, &info, VK_SUBPASS_CONTENTS_INLINE);
    if (vk_trace_file) {
        vk_trace("mrt-begin depth=%p extent=%ux%u samples=%u load=LOAD store=STORE", depth ? depth->key : NULL, w, h, samples);
        for (unsigned i = 0; i < count; ++i)
            if (images_rt[i]) vk_trace("mrt-slot=%u key=%p format=%u", i, images_rt[i]->key, (unsigned)formats[i]);
    }
    pass_open = pass_mrt = 1;
    pass_mrt_rp = rp;
    pass_color_key = images_rt[0]->key;
    pass_depth_key = depth ? depth->key : NULL;
    for (unsigned i = 0; i < 4; ++i) vk_dump_targets[i] = images_rt[i] ? images_rt[i]->key : NULL;
    memcpy(pass_mrt_views, views, sizeof views);
    cb_used = 1;
    return 1;
}
