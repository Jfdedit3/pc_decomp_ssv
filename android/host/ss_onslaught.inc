/* Onslaught's KingWave component. The event producer must supply a single
 * global completed wave and the distance order at that instant. An individual
 * driver's MissileWave rating is not a wave boundary. No guest hooks yet. */
#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned waves, end_wave;
    unsigned award[8], points[8];
} onslaught;

static const char *onslaught_field(const char *text, const char *section, const char *field)
{
    const char *start = strstr(text, section);
    if (!start) return NULL;
    start += strlen(section);
    const char *end = strstr(start, "/RaceSetup/");
    const char *p = strstr(start, field);
    return p && (!end || p < end) ? p + strlen(field) : NULL;
}

/* Read a NUL-terminated copy of the player's RaceSetup. Accept only the
 * integral points profile. Never partially reset a running event. */
static int onslaught_init(onslaught *race, const char *text)
{
    const char *king = "/RaceSetup/Scoring/KingWave:";
    const char *end = "/RaceSetup/Logic/EndGame:";
    onslaught state = {0};
    if (!onslaught_field(text, king, "Enabled = true;") ||
        !onslaught_field(text, end, "'End Condition Number Of Waves' = true;")) return 0;
    const char *p = onslaught_field(text, end, "'Num Waves To End Race' = ");
    double n;
    if (!p || sscanf(p, "%lf", &n) != 1 || !(n >= 1 && n <= 50) || n != (unsigned)n) return 0;
    state.end_wave = (unsigned)n;
    for (unsigned i = 0; i < 8; ++i) {
        char key[48];
        snprintf(key, sizeof key, "'Points For Distance Pos %u' = ", i + 1);
        p = onslaught_field(text, king, key);
        if (!p || sscanf(p, "%lf", &n) != 1 || !(n >= 0 && n <= 10000) || n != (unsigned)n) return 0;
        state.award[i] = (unsigned)n;
    }
    *race = state;
    return 1;
}

/* order[0] is the helicopter target. Keep the game's distance tiebreaks.
 * Returns 0 on invalid/duplicate input, 1 on award, 2 on final award. */
static int onslaught_wave(onslaught *race, unsigned wave, const unsigned order[8])
{
    if (wave != race->waves + 1 || wave > race->end_wave) return 0;
    unsigned mask = 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (order[i] >= 8 || (mask & (1u << order[i]))) return 0;
        mask |= 1u << order[i];
    }
    for (unsigned i = 0; i < 8; ++i) race->points[order[i]] += race->award[i];
    race->waves = wave;
    return wave == race->end_wave ? 2 : 1;
}
