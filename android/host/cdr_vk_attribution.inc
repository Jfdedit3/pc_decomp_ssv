/* Opt-in, allocation-free attribution. No image reads or extra GPU commands.
 * Site tables are deliberately bounded; overflow counts are explicit. */
static int attribution_enabled;
static unsigned attribution_lines;
static uint32_t attribution_draw_target;
static struct {
    uint64_t count[6], wall_ns[6], cpu_ns[6];
    uint64_t queue_count, queue_wall_ns, queue_cpu_ns;
    struct { unsigned site, count; } submits[24];
    struct { uint32_t serial, layout, width, height, active, target; unsigned count; } samples[24];
    unsigned submit_n, sample_n, submit_overflow, sample_overflow;
} attribution;

static uint64_t attribution_cpu_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static void attribution_submit(unsigned site)
{
    if (!attribution_enabled) return;
    unsigned i;
    for (i = 0; i < attribution.submit_n; ++i)
        if (attribution.submits[i].site == site) break;
    if (i == 24) { ++attribution.submit_overflow; return; }
    if (i == attribution.submit_n) {
        attribution.submits[i].site = site;
        ++attribution.submit_n;
    }
    ++attribution.submits[i].count;
}

static void attribution_sample(uint32_t serial, uint32_t layout, uint32_t w, uint32_t h, uint32_t active)
{
    if (!attribution_enabled) return;
    unsigned i;
    for (i = 0; i < attribution.sample_n; ++i)
        if (attribution.samples[i].serial == serial && attribution.samples[i].layout == layout &&
            attribution.samples[i].active == active && attribution.samples[i].target == attribution_draw_target) break;
    if (i == 24) { ++attribution.sample_overflow; return; }
    if (i == attribution.sample_n) {
        attribution.samples[i].serial = serial;
        attribution.samples[i].layout = layout;
        attribution.samples[i].width = w;
        attribution.samples[i].height = h;
        attribution.samples[i].active = active;
        attribution.samples[i].target = attribution_draw_target;
        ++attribution.sample_n;
    }
    ++attribution.samples[i].count;
}

static void attribution_present(uint32_t frame)
{
    if (!attribution_enabled) return;
    /* A launch cannot produce unbounded attribution output. One summary plus
     * at most 48 detail records per frame; hard stop after 60000 records. */
    if (attribution_lines < 60000) {
        attribution_log("[vk-attrib] frame=%u end_ns=%llu queue_submits=%llu wall_us=%.3f cpu_us=%.3f",
            frame, (unsigned long long)slow_now(), (unsigned long long)attribution.queue_count,
            attribution.queue_wall_ns / 1e3, attribution.queue_cpu_ns / 1e3);
        ++attribution_lines;
        static const char *const reasons[] = {
            "slot", "host-write", "readback", "present-reuse", "acquire", "recovery"
        };
        for (unsigned i = 0; i < 6; ++i) if (attribution.count[i]) {
            attribution_log("[vk-attrib] frame=%u wait=%s count=%llu wall_us=%.3f cpu_us=%.3f",
                frame, reasons[i], (unsigned long long)attribution.count[i],
                attribution.wall_ns[i] / 1e3, attribution.cpu_ns[i] / 1e3);
            ++attribution_lines;
        }
        for (unsigned i = 0; i < attribution.submit_n; ++i) {
            attribution_log("[vk-attrib] frame=%u submit_site=%u count=%u", frame,
                attribution.submits[i].site, attribution.submits[i].count);
            ++attribution_lines;
        }
        for (unsigned i = 0; i < attribution.sample_n; ++i) {
            attribution_log("[vk-attrib] frame=%u sampler_serial=%u old_layout=%u size=%ux%u splits=%u active=%u next_target=%u same_target=%u",
                frame, attribution.samples[i].serial, attribution.samples[i].layout,
                attribution.samples[i].width, attribution.samples[i].height, attribution.samples[i].count,
                attribution.samples[i].active, attribution.samples[i].target,
                attribution.samples[i].active == attribution.samples[i].target);
            ++attribution_lines;
        }
        if (attribution.submit_overflow || attribution.sample_overflow) {
            attribution_log("[vk-attrib] frame=%u overflow_submit=%u overflow_sample=%u", frame,
                attribution.submit_overflow, attribution.sample_overflow);
            ++attribution_lines;
        }
    }
    memset(&attribution, 0, sizeof attribution);
}
