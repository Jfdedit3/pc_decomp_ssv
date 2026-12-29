/* The PC copy lists both circuits and eleven bonus cars in resident.ark
 * itself. Filtering filenames would leave selectable but unplayable entries.
 * Use private XML copies, in the same byte slots, for this game process only.
 * Keep car IDs and their order intact for existing profiles and opponents. */
enum { RESIDENT_MODES = 1, RESIDENT_QUARRY_OFF = 2 };
typedef struct { uint32_t offset, size; char *text; } quarry_xml;
static quarry_xml quarry_tables[3];

/* Exact shipped tags. Avoid changing similarly named audio files, the
 * seventeen promotional variants in UnlockableDLCCars or credit thresholds. */
static int quarry_filter(char *cars, char *initial, char *tracks)
{
    static const char *const ids[] = {
        "Musclecar_17", "Musclecar_18", "Musclecar_19", "Supercar_17",
        "Supercar_18", "Supercar_19", "Supercar_20", "Truck_09",
        "Unique_21", "Unique_22", "Unique_23"
    };
    static const char enabled[] = "Locked=\"false\" Player=\"true\"";
    static const char hidden[] = "Locked=\"true\" Player=\"false\"";
    _Static_assert(sizeof enabled == sizeof hidden, "same length car flags");
    char *start = strstr(initial, "<InitialCars>");
    char *stop = start ? strstr(start, "</InitialCars>") : NULL;
    if (!stop) return 0;
    for (unsigned i = 0; i < sizeof ids / sizeof *ids; ++i) {
        char tag[64];
        snprintf(tag, sizeof tag, "<Car ID=\"%s\" ", ids[i]);
        char *car = strstr(cars, tag);
        char *end = car ? strchr(car, '>') : NULL;
        char *flags = car ? strstr(car, enabled) : NULL;
        if (!end || !flags || flags >= end || strstr(car + 1, tag)) return 0;
        memcpy(flags, hidden, sizeof hidden - 1);
        snprintf(tag, sizeof tag, "<Car Name=\"%s\"/>", ids[i]);
        char *entry = strstr(start, tag);
        if (!entry || entry >= stop) return 0;
        memset(entry, ' ', strlen(tag));
    }
    static const char *const routes[] = {
        "<Track Name=\"Quarry\" SubTrack=\"A\"/>",
        "<Track Name=\"nem_quarry\" SubTrack=\"A\"/>"
    };
    /* In modes builds this is the final expanded playlist, including added
     * modes, rather than a second overlay of the original track table. */
    for (unsigned i = 0; i < 2; ++i) {
        size_t n = strlen(routes[i]);
        unsigned count = 0;
        for (char *p = tracks; (p = strstr(p, routes[i])); p += n) {
            memset(p, ' ', n);
            ++count;
        }
        if (count < (i ? 1u : 5u)) return 0;
    }
    return 1;
}

static int quarry_load(int fd, int64_t base, int64_t size)
{
    /* ARK payload metadata starts at byte 24. The previous length after
     * each entry repeats its length, followed by its actual member hash. */
    static const uint32_t keys[] = {0x44c34b08, 0xb08563f8, 0x7a645756};
    struct stat st;
    if (base < 0) {
        if (fstat(fd, &st)) return 0;
        size = st.st_size;
        base = 0;
    }
    uint32_t h[6];
    if (size < 24 || size > INT64_MAX - base || pread(fd, h, sizeof h, base) != sizeof h ||
        h[0] != 0x10000 || h[3] != 16 || !h[2] || h[2] > 65536 ||
        h[1] != 16 + h[2] * 20 || h[1] + 8 > size) return 0;
    size_t bytes = h[2] * 20;
    uint32_t *toc = malloc(bytes);
    if (!toc) return 0;
    int ok = 0;
    quarry_xml tables[3] = {0};
    if (pread(fd, toc, bytes, base + 24) != (ssize_t)bytes) goto done;
    for (unsigned i = 0; i < h[2]; ++i) {
        const uint32_t *r = toc + i * 5;
        for (unsigned j = 0; j < 3; ++j) {
            if (r[4] != keys[j]) continue;
            if (tables[j].size || r[0] || !r[2] || r[2] > 65536 || r[2] != r[3] ||
                r[1] < h[1] + 8 || (int64_t)r[1] + r[2] > size) goto done;
            tables[j].offset = r[1];
            tables[j].size = r[2];
        }
    }
    for (unsigned i = 0; i < 3; ++i) {
        quarry_xml *t = &tables[i];
        if (!t->size || !(t->text = calloc(t->size + 1, 1))) goto done;
        if (i == 2 && modes_xml) {
            if (modes_xml_at != t->offset || modes_xml_size != t->size) goto done;
            memcpy(t->text, modes_xml, t->size);
        } else if (pread(fd, t->text, t->size, base + t->offset) != t->size) goto done;
        if (strlen(t->text) != t->size || !strstr(t->text, "</Root>")) goto done;
    }
    if (!quarry_filter(tables[0].text, tables[1].text, tables[2].text)) goto done;
    memcpy(quarry_tables, tables, sizeof tables);
    ok = 1;
done:
    if (!ok) for (unsigned i = 0; i < 3; ++i) free(tables[i].text);
    free(toc);
    return ok;
}

static int ss_resident_open(int fd, int64_t base, int64_t size)
{
    int filters = ss_modes_open(fd, base, size) ? RESIDENT_MODES : 0;
    const char *enabled = getenv("SS_QUARRY_ENABLED");
    if (!enabled || strcmp(enabled, "0")) return filters;
    static int checked, hidden;
    pthread_mutex_lock(&modes_lock);
    if (!checked) {
        hidden = quarry_load(fd, base, size);
        checked = 1;
        if (hidden) void_log("[quarry] disabled, hid 2 tracks and 11 bonus cars");
        else void_log("[quarry] unsupported resident.ark, original tables kept");
    }
    pthread_mutex_unlock(&modes_lock);
    return filters | (hidden ? RESIDENT_QUARRY_OFF : 0);
}

static void ss_resident_read(int filters, void *out, uint64_t pos, size_t count)
{
    if (filters & RESIDENT_MODES) ss_modes_read(out, pos, count);
    if (filters & RESIDENT_QUARRY_OFF) {
        for (unsigned i = 0; i < 3; ++i) {
            const quarry_xml *t = &quarry_tables[i];
            modes_span(out, pos, count, t->offset, t->text, t->size);
        }
    }
}
