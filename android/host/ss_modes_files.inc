/* Included by files.c. Apply the local ARK changes only to read buffers.
 * The add-on carries route keys, seconds and coordinates, never a playlist. */
#include <zlib.h>
#include <stdatomic.h>
#include <math.h>
#include "ss_onslaught.inc"

typedef struct {
    uint32_t key, seconds, count;
    float point[64][3];
} deadline_route;
_Static_assert(sizeof(deadline_route) == 780, "SSDL0003 route layout");
static deadline_route modes_routes[12];
static uint32_t truck_routes[5], truck_type_at;
static uint32_t air_routes[9], air_type_at;
static char *air_rules;
const char *ss_modes_air_rules(void) { return air_rules; }
static char *modes_xml;
static uint32_t modes_xml_at, modes_xml_size, modes_type_at;
static float modes_bonus, modes_multiplier;
static _Atomic int modes_loaded;
static pthread_mutex_t modes_lock = PTHREAD_MUTEX_INITIALIZER;

int ss_modes_enabled(void) { return atomic_load(&modes_loaded); }

static const deadline_route *modes_route(uint32_t key)
{
    for (unsigned i = 0; i < 12; ++i)
        if (modes_routes[i].key == key) return &modes_routes[i];
    return NULL;
}

float ss_modes_route(uint32_t key, float points[64][3], unsigned *count, float *normal, float *drift)
{
    const deadline_route *r = modes_route(key);
    *count = r ? r->count : 0;
    *normal = modes_bonus;
    *drift = modes_bonus * modes_multiplier;
    if (!r) return 0;
    memcpy(points, r->point, sizeof r->point);
    return (float)r->seconds;
}

static int modes_read_table(void)
{
    char path[1100];
    uint8_t *packed = NULL;
    snprintf(path, sizeof path, "%s/deadline.bin", data_root);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(path, sizeof path, "%s/modes/deadline.bin", game_root);
        f = packed_fopen(path, &packed);
    }
    if (!f) { free(packed); return 0; }
    char magic[8] = {0};
    uint32_t crc;
    int got_magic = fread(magic, 1, 8, f) == 8;
    int air = got_magic && !memcmp(magic, "SSDL0005", 8);
    int split = air || (got_magic && !memcmp(magic, "SSDL0004", 8));
    int valid = (split || !memcmp(magic, "SSDL0003", 8)) &&
        fread(&crc, 4, 1, f) == 1 && fread(modes_routes, sizeof modes_routes, 1, f) == 1;
    if (valid) {
        uint32_t check = crc32(0, (Bytef *)modes_routes, sizeof modes_routes);
        if (split) {
            valid = fread(truck_routes, sizeof truck_routes, 1, f) == 1;
            check = crc32(check, (Bytef *)truck_routes, sizeof truck_routes);
        }
        if (air) {
            valid = valid && fread(air_routes, sizeof air_routes, 1, f) == 1;
            check = crc32(check, (Bytef *)air_routes, sizeof air_routes);
        }
        valid = valid && fgetc(f) == EOF && check == crc;
    }
    fclose(f);
    free(packed);
    for (unsigned i = 0; valid && i < 12; ++i) {
        deadline_route *r = &modes_routes[i];
        valid = modes_route(r->key) == r && r->seconds && r->seconds <= 120 && r->count && r->count <= 64;
        for (unsigned j = 0; valid && j < r->count; ++j)
            for (unsigned k = 0; k < 3; ++k)
                if (!(fabsf(r->point[j][k]) < 100000)) valid = 0;
    }
    if (!valid) void_log("[modes] ignored unknown or invalid deadline.bin");
    return valid;
}

/* Subset used by TrackFiltration. Preserve all original element bytes and
 * attributes. Reclaim comments and formatting space for the new entries.
 * Fail closed on a different schema or if the original slot cannot fit. */
static char *modes_tag(char *xml, const char *tag, const char *name)
{
    for (char *p = xml; (p = strstr(p, tag)); p += strlen(tag)) {
        char *end = strchr(p, '>');
        if (!end) break;
        char *attr = strstr(p, name);
        if (attr && attr < end) return p;
    }
    return NULL;
}

static int modes_insert(char *xml, size_t capacity, char *at, const char *addition)
{
    size_t n = strlen(addition);
    if (!at || strlen(xml) + n > capacity) return 0;
    memmove(at + n, at, strlen(at) + 1);
    memcpy(at, addition, n);
    return 1;
}

static int modes_add_tracks(char *xml, size_t size, int quarry, int trucks)
{
    const char *name = trucks ? "NemesisRace" : "TimeTrialPlus";
    char *play = modes_tag(xml, "<PlayMode ", trucks ? " Name=\"SplitScreen\"" : " Name=\"SinglePlayer\"");
    char *trial = modes_tag(xml, "<GameMode ", trucks ? " Name=\"Nemesis\"" : " Name=\"TimeTrial\"");
    if (!play || !trial || strstr(xml, trucks ? "\"NemesisRace\"" : "\"TimeTrialPlus\"")) return 0;
    char *end = strstr(trial, "</GameMode>");
    if (!end) return 0;
    char row[128], def[2048];
    snprintf(row, sizeof row, "<PlayableGameMode Name=\"%s\"/>", name);
    snprintf(def, sizeof def, "<GameMode Name=\"%s\"%s><Tracks>", name,
             trucks ? " SplitScreenName=\"NemesisRace\"" : "");
    unsigned count = 0;
    for (char *p = trial; (p = strstr(p, "<Track ")) && p < end; p += 7) {
        char level[64], sub[16], key[90];
        char *stop = strstr(p, "/>");
        if (!stop || stop >= end || sscanf(p, "<Track Name=\"%63[A-Za-z0-9_]\" SubTrack=\"%15[A-Za-z0-9_]\"", level, sub) != 2)
            return 0;
        if (!quarry && !strcasecmp(level, trucks ? "nem_quarry" : "Quarry")) continue;
        snprintf(key, sizeof key, "%s/%s", level, sub);
        uint32_t hash = 0;
        for (char *c = key; *c; ++c) hash = hash * 31 + (*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
        if (trucks) {
            unsigned i = 0;
            while (i < 5 && truck_routes[i] != hash) ++i;
            if (i == 5) continue;
        } else if (!modes_route(hash)) continue;
        size_t used = strlen(def), n = stop + 2 - p;
        if (++count > (trucks ? 5 : 12) || used + n + 32 > sizeof def) return 0;
        memcpy(def + used, p, n);
        def[used + n] = 0;
    }
    strcat(def, "</Tracks></GameMode>");
    if (!count || strlen(xml) + strlen(row) + strlen(def) > size ||
        !strstr(xml, "</GameModes>") || !modes_insert(xml, size, strstr(play, "</PlayMode>"), row) ||
        !modes_insert(xml, size, strstr(xml, "</GameModes>"), def)) return 0;
    void_log("[modes] %s routes %u, local playlist %zu/%zu", name, count, strlen(xml), size);
    return 1;
}

static int modes_add_air(char *xml, size_t size, int quarry, int truck_quarry)
{
    char def[1600] = "<GameMode Name=\"KingOfTheAir\" SplitScreenName=\"KingOfTheAir\"><Tracks>";
    unsigned seen = 0, count = 0;
    for (char *p = xml; (p = strstr(p, "<Track ")); p += 7) {
        char level[64], sub[16], key[90];
        char *end = strstr(p, "/>");
        if (!end || sscanf(p, "<Track Name=\"%63[A-Za-z0-9_]\" SubTrack=\"%15[A-Za-z0-9_]\"", level, sub) != 2) return 0;
        if ((!quarry && !strcasecmp(level, "Quarry")) ||
            (!truck_quarry && !strcasecmp(level, "nem_quarry"))) continue;
        snprintf(key, sizeof key, "%s/%s", level, sub);
        uint32_t hash = 0;
        for (char *c = key; *c; ++c) hash = hash * 31 + (*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
        unsigned i = 0;
        while (i < 9 && air_routes[i] != hash) ++i;
        if (i == 9 || (seen & (1u << i))) continue;
        seen |= 1u << i;
        size_t used = strlen(def), n = end + 2 - p;
        if (used + n + 32 >= sizeof def) return 0;
        memcpy(def + used, p, n); def[used + n] = 0; ++count;
    }
    strcat(def, "</Tracks></GameMode>");
    const char *row = "<PlayableGameMode Name=\"KingOfTheAir\"/>";
    char *solo = modes_tag(xml, "<PlayMode ", " Name=\"SinglePlayer\"");
    char *split = modes_tag(xml, "<PlayMode ", " Name=\"SplitScreen\"");
    if (!count || !solo || !split || strlen(xml) + 2 * strlen(row) + strlen(def) > size) return 0;
    if (!modes_insert(xml, size, strstr(split, "</PlayMode>"), row)) return 0;
    solo = modes_tag(xml, "<PlayMode ", " Name=\"SinglePlayer\"");
    if (!modes_insert(xml, size, strstr(solo, "</PlayMode>"), row) ||
        !modes_insert(xml, size, strstr(xml, "</GameModes>"), def)) return 0;
    void_log("[modes] Onslaught routes %u, local playlist %zu/%zu", count, strlen(xml), size);
    return 1;
}

static int modes_playlist(char *xml, size_t size, int quarry, int truck_quarry)
{
    char *out = xml;
    for (char *p = xml; *p;) {
        if (!strncmp(p, "<!--", 4)) {
            p = strstr(p + 4, "-->");
            if (!p) return 0;
            p += 3;
        } else if (strchr(" \t\r\n", *p)) ++p;
        else {
            if (*p != '<') return 0;
            char *end = strchr(p, '>');
            if (!end) return 0;
            size_t n = end + 1 - p;
            memmove(out, p, n);
            out += n;
            p += n;
        }
    }
    *out = 0;
    if (!modes_add_tracks(xml, size, quarry, 0)) return 0;
    if (truck_type_at && !modes_add_tracks(xml, size, truck_quarry, 1)) truck_type_at = 0;
    if (air_type_at && !modes_add_air(xml, size, quarry, truck_quarry)) return 0;
    size_t used = strlen(xml);
    memset(xml + used, ' ', size - used);
    return 1;
}

static int modes_has_quarry(int trucks)
{
    const char *enabled = getenv("SS_QUARRY_ENABLED");
    if (enabled && !strcmp(enabled, "0")) return 0;
    const char *levels[] = {"Quarry.ark", "Quarry\\Sectors\\Quarry.stream.ark"};
    for (unsigned i = 0; i < 2; ++i) {
        char path[1200];
        const char *truck[] = {"Nem_Quarry.ark", "Nem_Quarry\\Sectors\\Nem_Quarry.stream.ark"};
        snprintf(path, sizeof path, "C:\\Games\\SplitSecond\\data\\environments\\levels\\%s", trucks ? truck[i] : levels[i]);
        char *host = void_path_to_host(path);
        struct stat st;
        int ok = host && (!stat(host, &st) || !packed_stat(host, &st)) && st.st_size > 0;
        free(host);
        if (!ok) return 0;
    }
    return 1;
}

int ss_modes_has_sound(void)
{
    const char *names[] = {"dlcmenu.fev", "dlcmenu.fsb"};
    for (unsigned i = 0; i < 2; ++i) {
        char path[256];
        snprintf(path, sizeof path, "C:\\Games\\SplitSecond\\data\\audio\\release\\menu\\%s", names[i]);
        char *host = void_path_to_host(path);
        struct stat st;
        int ok = host && (!stat(host, &st) || !packed_stat(host, &st)) && st.st_size > 0;
        free(host);
        if (!ok) return 0;
    }
    return 1;
}

int ss_modes_has_effects(void)
{
    const char *names[] = {"3wavesleft", "kingoftheair_intro", "nemesisrace_intro", "blue_barrel_8", "blue_barrel_9"};
    for (unsigned i = 0; i < 5; ++i) {
        char path[256];
        snprintf(path, sizeof path, "C:\\Games\\SplitSecond\\data\\modes\\audio\\%s.wav", names[i]);
        char *host = void_path_to_host(path);
        struct stat st;
        int ok = host && (!stat(host, &st) || !packed_stat(host, &st)) && st.st_size > 44 && st.st_size < (4 << 20);
        free(host);
        if (!ok) return 0;
    }
    return 1;
}

/* Same mount and path for loose files and read-through ZIPs. The caller
 * closes the stream before freeing the optional fmemopen backing store. */
FILE *ss_modes_effect_file(const char *name, uint8_t **packed)
{
    char path[256];
    *packed = NULL;
    snprintf(path, sizeof path, "C:\\Games\\SplitSecond\\data\\modes\\audio\\%s.wav", name);
    char *host = void_path_to_host(path);
    FILE *f = host ? packed_fopen(host, packed) : NULL;
    free(host);
    return f;
}

static uint32_t modes_truck_type(int fd, int64_t base, uint32_t offset, uint32_t size)
{
    if (!offset || !size || size > 524288) return 0;
    char *buf = calloc(size + 1, 1);
    uint32_t result = 0;
    if (buf && pread(fd, buf, size, base + offset) == size) {
        char *mode = strstr(buf, "/RaceSetup/Game Mode:");
        char *type = mode ? strstr(mode, "'Survival Race'") : NULL;
        if (type && strstr(buf, "'Number of Laps' = 5 ") && strstr(buf, "'Max players' = 2 ") &&
            strstr(buf, "'End Condition Laps' = true;") && strstr(buf, "Selection0 = TruckSurvivalRace.params;") &&
            strstr(buf, "'Rank By' = 'Distance Raced';"))
            result = offset + (type - buf);
    }
    free(buf);
    return result;
}

static int modes_air_controls(const char *air, uint32_t offset, const char *target, uint32_t helicopter);
static int modes_air_hud(const char *hud, uint32_t offset);

static int modes_load(int fd, int64_t base, int64_t size)
{
    /* Check before both the legacy profile override and loose/packed game files.
     * The menu and audio hooks only run after this loader succeeds. */
    const char *enabled = getenv("SS_XBOX_MODES_ENABLED");
    if (enabled && !strcmp(enabled, "0")) {
        void_log("[modes] disabled by launcher");
        return 0;
    }
    if (!modes_read_table()) return 0;
    struct stat st;
    if (base < 0) {
        if (fstat(fd, &st)) return 0;
        size = st.st_size;
        base = 0;
    }
    uint32_t header[6], xml = 0, rules = 0, xn = 0, rn = 0;
    if (size < 24 || pread(fd, header, 24, base) != 24 || header[0] != 0x10000 ||
        header[2] > 65536 || 24 + header[2] * 20 > size) return 0;
    size_t len = header[2] * 20;
    uint32_t *toc = malloc(len);
    if (!toc) return 0;
    uint32_t trucks = 0, tn = 0, truck_params = 0, air = 0, an = 0, helicopter = 0, hn = 0;
    uint32_t hud = 0, hud_size = 0;
    if (pread(fd, toc, len, base + 24) == (ssize_t)len) {
        for (unsigned i = 0; i < header[2]; ++i) {
            uint32_t *r = toc + i * 5;
            if (r[0] || r[2] != r[3] || (int64_t)r[1] + r[2] > size) continue;
            if (r[4] == 0x7a645756) { xml = r[1]; xn = r[2]; }
            if (r[4] == 0x9addcb05) { rules = r[1]; rn = r[2]; }
            if (r[4] == 0x953cf949) { trucks = r[1]; tn = r[2]; }
            if (r[4] == 0xa3443f8a) truck_params = r[2];
            if (r[4] == 0x2d3aafb9) { air = r[1]; an = r[2]; }
            if (r[4] == 0xddf1ea5f) { helicopter = r[1]; hn = r[2]; }
            if (r[4] == 0x64ecfe4f) { hud = r[1]; hud_size = r[2]; }
        }
    }
    free(toc);
    if (!xml || !rules || !xn || !rn || xn > 65536 || rn > 524288) return 0;
    char *buf = calloc(rn + 1, 1), *playlist = calloc(xn + 1, 1);
    if (!buf || !playlist || pread(fd, buf, rn, base + rules) != rn ||
        pread(fd, playlist, xn, base + xml) != xn) goto fail;
    char *mode = strstr(buf, "/RaceSetup/Game Mode:");
    char *type = mode ? strstr(mode, "'Time Trial Plus'") : NULL;
    char *logic = strstr(buf, "/RaceSetup/Logic/Pickup:");
    char *bonus = logic ? strstr(logic, "'Freeze pickup time bonus'") : NULL;
    char *drift = logic ? strstr(logic, "'Pickup Drift Multiplier'") : NULL;
    if (truck_routes[0] && truck_params) truck_type_at = modes_truck_type(fd, base, trucks, tn);
    if (air_routes[0] && air && an && an <= 524288) {
        air_rules = calloc(an + 1, 1);
        onslaught profile;
        if (air_rules && pread(fd, air_rules, an, base + air) == an && onslaught_init(&profile, air_rules)) {
            char *section = strstr(air_rules, "/RaceSetup/Game Mode:");
            char *type = section ? strstr(section, "'King of the Air'") : NULL;
            if (type) air_type_at = air + (type - air_rules);
        }
        if (!air_type_at) { free(air_rules); air_rules = NULL; goto fail; }
        char *target = helicopter && hn && hn <= 524288 ? calloc(hn + 1, 1) : NULL;
        int reflect = target && pread(fd, target, hn, base + helicopter) == hn &&
            modes_air_controls(air_rules, air, target, helicopter);
        free(target);
        void_log("[modes] Onslaught missile reflection %s", reflect ? "enabled" : "unsupported profile");
        if (reflect && hud && hud_size && hud_size <= 524288) {
            char *text = calloc(hud_size + 1, 1);
            int visible = text && pread(fd, text, hud_size, base + hud) == hud_size && modes_air_hud(text, hud);
            free(text);
            if (visible) void_log("[modes] Onslaught Power Bar enabled in Chase and Bumper");
        }
    }
    if (!type || !bonus || !drift ||
        sscanf(bonus, "'Freeze pickup time bonus' = %f", &modes_bonus) != 1 ||
        sscanf(drift, "'Pickup Drift Multiplier' = %f", &modes_multiplier) != 1 ||
        !(modes_bonus > 0 && modes_bonus <= 3 && modes_multiplier > 0 && modes_multiplier <= 10) ||
        !modes_playlist(playlist, xn, modes_has_quarry(0), truck_type_at && modes_has_quarry(1))) goto fail;
    modes_xml_at = xml;
    modes_xml_size = xn;
    modes_xml = playlist;
    modes_type_at = rules + (type - buf);
    free(buf);
    void_log("[modes] Deadline XML=%u type=%u normal=%.2f drift=%.2f", xml, modes_type_at,
             modes_bonus, modes_bonus * modes_multiplier);
    return 1;
fail:
    free(buf);
    free(playlist);
    void_log("[modes] unsupported local rules or playlist");
    return 0;
}

static int ss_modes_open(int fd, int64_t base, int64_t size)
{
    static int checked;
    pthread_mutex_lock(&modes_lock);
    if (!checked) {
        modes_loaded = modes_load(fd, base, size);
        checked = 1;
    }
    pthread_mutex_unlock(&modes_lock);
    return ss_modes_enabled();
}

static void modes_span(uint8_t *out, uint64_t pos, size_t count, uint64_t at, const char *bytes, size_t n)
{
    uint64_t begin = pos > at ? pos : at;
    uint64_t end = pos + count < at + n ? pos + count : at + n;
    if (begin < end) memcpy(out + (begin - pos), bytes + (begin - at), end - begin);
}

/* Use the PC Air Revenge charge rewards. The guest still checks the live
 * target and price in 42CE80 and handles the salvo in 4E73B0. Keep the
 * leader's helicopter alive for 20 waves (4 damage per full return). */
typedef struct {
    const char *section, *from, *to;
    uint64_t at;
} air_field;
static air_field air_fields[] = {
    {"/RaceSetup/Logic/PowerBar:", "Enabled = false;", "Enabled = true; ", 0},
    {"/RaceSetup/Logic/PowerBar/MissileWave:", "Enabled = false;", "Enabled = true; ", 0},
    {"/RaceSetup/Logic/PowerBar/MissileWave:", "'Missile Dodge' = 0.0 ", "'Missile Dodge' = 5.0 ", 0},
    {"/RaceSetup/Logic/PowerBar/MissileWave:", "'Perfect Wave Bonus' = 0.0 ", "'Perfect Wave Bonus' =30.0 ", 0},
    {"/GameLogic/Nemesis/TargetLeaderHelicopter/cNemesisThrowDebrisComponent/Release Mechanics/ReleaseMechanicMissile:",
     "'Player Attacking Chopper Enabled' = false;", "'Player Attacking Chopper Enabled' = true; ", 0},
    {"/GameLogic/Nemesis/TargetLeaderHelicopter/cNemesisPlayerTriggerableComponent:",
     "HelicopterLife = 4 ", "HelicopterLife=128 ", 0},
};
static int air_reflect;
/* GameModeHUDs/KingOfTheAir.params controls the DialsPower movie separately
 * from the charge logic. 7CBCD0 -> 55A52A -> 567FF0 reads this every frame.
 * Bonnet and both split-screen views already have the bar enabled. */
static air_field air_hud_fields[] = {
    {"/RaceSetupHUD/Chase:", "'Power Bar Turned On' = false;", "'Power Bar Turned On' = true; ", 0},
    {"/RaceSetupHUD/Bumper:", "'Power Bar Turned On' = false;", "'Power Bar Turned On' = true; ", 0},
};
static int air_show_bar;

static int modes_air_field(air_field *edit, const char *text, uint32_t offset)
{
    const char *start = strstr(text, edit->section);
    if (!start || strlen(edit->from) != strlen(edit->to)) return 0;
    const char *end = strstr(start, "\n/"), *field = strstr(start, edit->from);
    if (!field || (end && field >= end)) return 0;
    edit->at = (uint64_t)offset + (field - text);
    return 1;
}

static int modes_air_hud(const char *hud, uint32_t offset)
{
    air_show_bar = modes_air_field(&air_hud_fields[0], hud, offset) &&
                   modes_air_field(&air_hud_fields[1], hud, offset);
    return air_show_bar;
}

/* All six edits or none. Check the original section boundaries and preserve
 * every byte offset for partial reads, including archives inside a ZIP. */
static int modes_air_controls(const char *air, uint32_t offset, const char *target, uint32_t helicopter)
{
    air_reflect = air_show_bar = 0;
    if (!strstr(air, "Selection0 = TargetLeaderHelicopter.params;")) return 0;
    for (size_t i = 0; i < sizeof air_fields / sizeof air_fields[0]; ++i) {
        int race = !strncmp(air_fields[i].section, "/RaceSetup/", 11);
        if (!modes_air_field(&air_fields[i], race ? air : target, race ? offset : helicopter)) return 0;
    }
    air_reflect = 1;
    return 1;
}

static void ss_modes_read(void *out, uint64_t pos, size_t count)
{
    modes_span(out, pos, count, modes_xml_at, modes_xml, modes_xml_size);
    /* Keep the distinct filename and score key, use the PC Time Trial enum. */
    modes_span(out, pos, count, modes_type_at, "'Time Trial'     ", 17);
    /* Experimental split-screen route set only. Race supplies lap/position
     * HUD and results. The local NemesisRace file supplies the truck logic. */
    if (truck_type_at) modes_span(out, pos, count, truck_type_at, "Race           ", 15);
    if (air_type_at) modes_span(out, pos, count, air_type_at, "'Air Strike'     ", 17);
    if (air_reflect)
        for (size_t i = 0; i < sizeof air_fields / sizeof air_fields[0]; ++i)
            modes_span(out, pos, count, air_fields[i].at, air_fields[i].to, strlen(air_fields[i].to));
    if (air_show_bar)
        for (size_t i = 0; i < sizeof air_hud_fields / sizeof air_hud_fields[0]; ++i)
            modes_span(out, pos, count, air_hud_fields[i].at, air_hud_fields[i].to, strlen(air_hud_fields[i].to));
}
