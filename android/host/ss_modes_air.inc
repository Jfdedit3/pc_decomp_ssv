/* Own interpretation of the readable KingWave/TargetLeaderHelicopter rules:
 * one award per global completed salvo; distance chooses the helicopter's
 * eligible target, while the ordinary score ranking chooses the winner.
 * Keep PC MissileWave points as well: both scorers are enabled in the rules. */
#include "ss_onslaught.inc"
#include <limits.h>

const char *ss_modes_air_rules(void);
static onslaught ons_race;
static float ons_distance[8];
static unsigned ons_seen, ons_applied, ons_end_ticks;
static int ons_ready;
static int32_t ons_total[8];
static uint32_t ons_dials[2];
static unsigned ons_hud_wave[2], ons_hud_score[2], ons_hud_rank[2];
static unsigned ons_score_seen;
static _Atomic uint32_t ons_debug_world;
static float ons_debug_power[2];
static unsigned ons_debug_targets[2];
static float ons_debug_hp[24];

static int ons_playing(void)
{
    if (!onslaught_active) return 0;
    uint32_t world = read_ptr(0xd5a1c8), logic = read_ptr(world + 0xe4);
    return local_setup(0xd62108) && logic && read_ptr(logic) == 0xba9a8c && MEM32(logic + 16) == 6;
}

int ss_modes_onslaught_playing(void) { return ons_playing(); }

/* Present opts in under menu-debug. Observe the actual GameLogicNew output
 * on the scoring tick because +40D can be cleared before the next Present. */
void ss_modes_onslaught_debug(uint32_t world) { ons_debug_world = world; }

/* 4DFCE0 resets 8 player rows and 24 actor rows. 4E7644 publishes the
 * helicopter's actual remaining fraction, separately from attack requests. */
static void ons_debug_health(uint32_t car)
{
    uint32_t slot = read_ptr(0xd02ed4);
    if (slot >= 9) return;
    uint32_t group = read_ptr(car + 0x80 + 4*slot);
    if (!group || group >= GUEST_USER_TOP - 12) return;
    uint32_t out = read_ptr(group + 8);
    if (!out || out >= GUEST_USER_TOP - 0x855c || !void_vm_readable(out, 0x855c)) return;
    uint32_t count = MEM32(out + 0x8558);
    if (count > 24) return;
    for (unsigned i = 0; i < count; ++i) {
        float hp = MEMF(out + 0x828 + 0x570*i);
        if (!(hp >= 0 && hp <= 1)) continue;
        if (ons_debug_hp[i] < 0 && hp > 0) ons_debug_hp[i] = hp;
        if (hp < ons_debug_hp[i]) {
            void_log("[modes] Onslaught helicopter hit actor %u hp %.7f -> %.7f", i, ons_debug_hp[i], hp);
            ons_debug_hp[i] = hp;
        }
    }
}

static void ons_debug_attack(uint32_t car, unsigned player)
{
    if (!player) ons_debug_health(car);
    uint32_t slot = read_ptr(0xd03970), power = read_ptr(0xd03214);
    if (slot >= 0x1d || power >= 0x1d) return;
    uint32_t comp = read_ptr(car + 0xa4 + 4*slot), bar = read_ptr(car + 0xa4 + 4*power);
    if (!bar || read_ptr(comp) != 0xba6ba8) return;
    uint32_t out = read_ptr(comp + 0x2c), charge = read_ptr(bar + 0x2c);
    if (!out || !charge || !void_vm_readable(out, 0x414) || !void_vm_readable(charge, 12)) return;
    float value = MEMF(charge + 8);
    unsigned targets = MEM32(out + 8);
    if (value != ons_debug_power[player] || targets != ons_debug_targets[player] || MEM8(out + 0x40d)) {
        /* 42CFBC sets this flag only after checking the price and the
         * level-specific button. It records acceptance, not impact. */
        void_log("[modes] Onslaught player %u power %.2f targets %u accepted %u cost %.2f",
            player, value, targets, MEM8(out + 0x40d) ? MEM32(out + 0x410) : 0u, MEMF(out + 4));
        ons_debug_power[player] = value;
        ons_debug_targets[player] = targets;
    }
}

static void ons_reset(void)
{
    const char *profile = ss_modes_air_rules();
    ons_ready = profile && onslaught_init(&ons_race, profile);
    memset(ons_distance, 0, sizeof ons_distance);
    memset(ons_total, 0, sizeof ons_total);
    memset(ons_hud_wave, 255, sizeof ons_hud_wave);
    memset(ons_hud_score, 255, sizeof ons_hud_score);
    memset(ons_hud_rank, 255, sizeof ons_hud_rank);
    ons_seen = ons_applied = ons_end_ticks = 0;
    ons_score_seen = 0;
    ons_debug_world = 0;
    ons_debug_power[0] = ons_debug_power[1] = -1;
    ons_debug_targets[0] = ons_debug_targets[1] = 0;
    for (unsigned i = 0; i < 24; ++i) ons_debug_hp[i] = -1;
    modes_effects_reset();
    void_log("[modes] Onslaught reset valid %d waves %u", ons_ready, ons_ready ? ons_race.end_wave : 0);
}

void ss_modes_air_reset(void (*lifted)(void))
{
    uint32_t car = read_ptr(g_ecx + 0x30);
    int first = onslaught_active && car && MEM32(car + 0x118) == 0;
    lifted();
    if (first) ons_reset();
}

/* cScoreMissileWave::Update supplies each driver's current distance. Pair
 * by the native world coordinates, not by scorer allocation/call order. */
void ss_modes_air_distance(void (*lifted)(void))
{
    uint32_t input = MEM32(g_esp + 8);
    lifted();
    if (!ons_playing() || !input || !void_vm_readable(input, 0x48)) return;
    if (!ons_ready) ons_reset();
    uint32_t world = read_ptr(0xd5a1c8), manager = read_ptr(world + 0xbc);
    uint32_t drivers = read_ptr(manager + 0x18), n = read_ptr(manager + 0x14);
    if (!drivers || n != 8) return;
    float best = INFINITY;
    unsigned match = 8;
    for (unsigned i = 0; i < n; ++i) {
        uint32_t driver = read_ptr(drivers + 4*i);
        uint32_t plan = read_ptr(read_ptr(driver + 0x18)), pos = read_ptr(plan + 0x1c);
        if (!pos || !void_vm_readable(pos, 20)) continue;
        float x = MEMF(pos + 8) - MEMF(input + 12);
        float y = MEMF(pos + 12) - MEMF(input + 16);
        float z = MEMF(pos + 16) - MEMF(input + 20);
        float d = x*x + y*y + z*z;
        if (d < best) { best = d; match = i; }
    }
    float distance = MEMF(input + 0x44);
    if (match < 8 && isfinite(distance) && best <= ss_modes_tuning.drift_match_radius * ss_modes_tuning.drift_match_radius) {
        ons_distance[match] = distance;
        ons_seen |= 1u << match;
    }
}

static void ons_order(unsigned order[8])
{
    for (unsigned i = 0; i < 8; ++i) {
        unsigned j = i;
        while (j && ons_distance[order[j-1]] < ons_distance[i]) { order[j] = order[j-1]; --j; }
        order[j] = i;
    }
}

/* The missile-scorer coordinate match observed only one driver on device.
 * The ordinary third ranking component evaluates Distance Raced for all cars.
 * Read that native ordinal, including its established distance tiebreak,
 * rather than pairing the human-only missile scorer with AI coordinates. */
void ss_modes_air_rank(void (*lifted)(void))
{
    uint32_t self = g_ecx;
    lifted();
    if (!ons_playing() || MEM32(self + 12) != 2) return;
    if (!ons_ready) ons_reset();
    if (!ons_ready) return;
    uint32_t car = read_ptr(self + 4), output = read_ptr(self + 8);
    unsigned driver = car ? MEM32(car + 0x118) : 8;
    if (driver >= 8 || !output || !MEM8(output + 12) || MEM32(output + 8) >= 8) return;
    ons_distance[driver] = 8.f - MEM32(output + 8);
    ons_seen |= 1u << driver;
}

/* 4F057D emits this only after the actor's current wave is active and its
 * outstanding-projectile count is zero. It is not a per-driver dodge rating. */
void ss_modes_air_wave(void)
{
    /* Called only at 4EFC00:L_4F05DF, after 4F05BF dispatched the global
     * completed-salvo event. Forwarding it to a listener cannot count it again. */
    if (!ons_playing() || !ons_ready || ons_race.waves >= ons_race.end_wave) return;
    unsigned order[8]; ons_order(order);
    int result = onslaught_wave(&ons_race, ons_race.waves + 1, order);
    if (!result) return;
    ons_applied = ons_end_ticks = 0;
    if (ons_race.end_wave - ons_race.waves == 3) modes_effects_play(0, NULL);
    void_log("[modes] Onslaught wave %u/%u seen %02x order %u,%u,%u,%u,%u,%u,%u,%u points %u,%u,%u,%u,%u,%u,%u,%u",
        ons_race.waves, ons_race.end_wave, ons_seen, order[0],order[1],order[2],order[3],order[4],order[5],order[6],order[7],
        ons_race.points[0],ons_race.points[1],ons_race.points[2],ons_race.points[3],ons_race.points[4],ons_race.points[5],ons_race.points[6],ons_race.points[7]);
    void_log("[modes] Onslaught scoring components %02x distances %.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f",
        ons_score_seen, ons_distance[0],ons_distance[1],ons_distance[2],ons_distance[3],ons_distance[4],ons_distance[5],ons_distance[6],ons_distance[7]);
}

/* 42ABD0 copies the native source property into cScoring's output. Add to
 * that source value on each tick, never to the previously augmented output. */
void ss_modes_air_score(void (*lifted)(void))
{
    uint32_t self = g_ecx;
    lifted();
    if (!ons_playing()) return;
    if (!ons_ready) ons_reset();
    if (!ons_ready) return;
    uint32_t car = read_ptr(self + 0x30), output = read_ptr(self + 0x2c), slot = MEM32(0xd02e24);
    unsigned driver = car ? MEM32(car + 0x118) : 8;
    uint32_t source = car && slot < 128 ? read_ptr(car + 0x80 + 4*slot) : 0;
    if (driver < 2 && ons_debug_world && ons_debug_world == read_ptr(0xd5a1c8))
        ons_debug_attack(car, driver);
    if (driver < 8 && !(ons_score_seen & (1u << driver))) {
        ons_score_seen |= 1u << driver;
        void_log("[modes] Onslaught scoring driver %u source %08x output %08x valid %u", driver,source,output,source ? MEM8(source+16) : 0);
    }
    if (driver >= 8 || !output) return;
    int32_t native = source && MEM8(source + 16) ? (int32_t)MEM32(source + 20) : 0;
    int64_t total = native + (int64_t)ons_race.points[driver];
    if (total < 0 || total > INT32_MAX) return;
    uint32_t value = output + 8;
    if (!MEM8(value + 8) || MEM32(value + 12) != (uint32_t)total) MEM8(value + 9) = 1;
    MEM8(value + 8) = 1; MEM32(value + 12) = (uint32_t)total;
    ons_total[driver] = (int32_t)total;
    ons_applied |= 1u << driver;
}

void ss_modes_air_leader(void (*lifted)(void))
{
    uint32_t self = g_ecx, input = MEM32(g_esp + 4);
    lifted();
    if (!ons_playing() || !ons_ready || !input || !void_vm_readable(input, 0xc04)) return;
    unsigned n = MEM32(input + 0xc00);
    if (n != 8) return;
    uint32_t ecx = g_ecx, edx = g_edx;
    unsigned target = UINT32_MAX;
    float distance = -INFINITY;
    for (unsigned i = 0; i < n; ++i) {
        uint32_t row = input + i * 0x168;
        if ((void_call_guest_this(0x4ee140, self, 1, &row) & 255) && ons_distance[i] > distance) {
            target = i; distance = ons_distance[i];
        }
    }
    g_eax = target; g_ecx = ecx; g_edx = edx;
    static unsigned last = UINT32_MAX;
    if (target != last) { last = target; void_log("[modes] Onslaught helicopter distance leader %u progress %.2f", target, distance); }
}

/* Use the existing EndGame path for every driver. Give score/ranking a full
 * update after the final award, then scope the native force-finish switch to
 * this component call. Do not retain a global debug switch into another mode. */
void ss_modes_air_end(void (*lifted)(void))
{
    int finish = ons_playing() && ons_ready && ons_race.waves == ons_race.end_wave && ons_applied == 255;
    uint32_t car = read_ptr(g_ecx + 0x30);
    if (finish && car && MEM32(car + 0x118) == 0) ++ons_end_ticks;
    finish = finish && ons_end_ticks >= ss_modes_tuning.wave_finish_ticks;
    if (finish && car && MEM32(car + 0x118) == 0 && ons_end_ticks == ss_modes_tuning.wave_finish_ticks)
        void_log("[modes] Onslaught final scores applied %02x, native finish after wave %u", ons_applied, ons_race.waves);
    uint8_t prior = MEM8(0xd5ef9c);
    if (finish) MEM8(0xd5ef9c) = 1;
    lifted();
    if (finish) MEM8(0xd5ef9c) = prior;
}

void ss_modes_air_dials(void (*lifted)(void))
{
    uint32_t self = g_ecx;
    lifted();
    if (!onslaught_active || !self || !void_vm_readable(self, 0x2c8)) return;
    unsigned player = MEM32(self + 0x2c4);
    if (onslaught_active) void_log("[modes] Onslaught HUD constructor id %u player %u", MEM32(self),player);
    if (player >= 2) return;
    ons_dials[player] = read_ptr(self + 0x2b4);
    void_log("[modes] Onslaught HUD player %u widget %08x", player, ons_dials[player]);
}

static void ons_invoke(uint32_t root, const char *name, int type, double number, const char *string)
{
    static uint32_t mem;
    if (!mem) mem = void_galloc(512);
    if (!mem) return;
    snprintf((char *)GPTR(mem), 96, "%s", name);
    memset(GPTR(mem + 96), 0, 64);
    if (type >= 0) {
        MEM32(mem + 128) = type;
        if (type == 3) memcpy(GPTR(mem + 136), &number, 8);
        else if (type == 4) {
            snprintf((char *)GPTR(mem + 160), 320, "%s", string);
            MEM32(mem + 136) = mem + 160;
        }
    }
    uint32_t args[] = {mem, mem + 96, mem + 128, type >= 0};
    void_call_guest_this(MEM32(MEM32(root) + 0x48), root, 4, args);
}

/* PC 560EB0 calls SetPosition with two strings: the one-based ordinal and
 * its dictionary suffix key. A single numeric GFx argument loses the suffix. */
static void ons_position(uint32_t root, unsigned rank, unsigned language)
{
    static uint32_t mem;
    if (!mem) mem = void_galloc(192);
    if (!mem) return;
    memset(GPTR(mem), 0, 192);
    memcpy(GPTR(mem), "SetPosition", 12);
    MEM32(mem + 64) = MEM32(mem + 80) = 4;
    MEM32(mem + 72) = mem + 96; MEM32(mem + 88) = mem + 128;
    snprintf((char *)GPTR(mem + 96), 16, "%u", rank);
    if (language != 7) snprintf((char *)GPTR(mem + 128), 64, "TEXT_POSITION_%u_SUFFIX", rank);
    uint32_t args[] = {mem, mem + 32, mem + 64, 2};
    void_call_guest_this(MEM32(MEM32(root) + 0x48), root, 4, args);
}

/* The PC movie has no wave exports. Own interpretation: use its existing
 * secondary-score counter for waves remaining, and its real position and
 * score widgets for the standings. This also supplies one HUD per camera. */
static void ons_hud_player(unsigned player)
{
    uint32_t root = read_ptr(read_ptr(ons_dials[player] + 0x68) + 4);
    if (!root || read_ptr(root) != 0xc41ca4) return;
    unsigned rank = 1, score = (unsigned)ons_total[player], wave = ons_race.end_wave - ons_race.waves;
    for (unsigned i = 0; i < 8; ++i)
        if (ons_total[i] > ons_total[player] || (ons_total[i] == ons_total[player] &&
            (ons_distance[i] > ons_distance[player] || (ons_distance[i] == ons_distance[player] && i < player)))) ++rank;
    if (wave == ons_hud_wave[player] && score == ons_hud_score[player] && rank == ons_hud_rank[player]) return;
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    const char *lang = getenv("SS_GAME_LANGUAGE");
    unsigned id = lang && *lang >= '1' && *lang <= '7' ? *lang - '0' : 0;
    /* LANG 1..7 follows GameLanguage.VALUES. Index 0 is the English fallback. */
    const char *const waves[] = {"WAVES", "WAVES", "VAGUES", "ONDATE", "WELLEN", "OLEADAS", "ВОЛНЫ", "FALE"};
    ons_invoke(root, "SetSecondaryScoreAltText", 4, 0, waves[id]);
    ons_invoke(root, "SetSecondaryScore", 3, wave, NULL);
    ons_invoke(root, "SecondaryScoreShow", -1, 0, NULL);
    ons_position(root, rank, id);
    ons_invoke(root, "SetNumRacers", 3, 8, NULL);
    ons_invoke(root, "PositionShow", -1, 0, NULL);
    ons_invoke(root, "SetLargeScore", 3, score, NULL);
    ons_invoke(root, "LargeScoreShow", -1, 0, NULL);
    g_eax = eax; g_ecx = ecx; g_edx = edx;
    ons_hud_wave[player] = wave; ons_hud_score[player] = score; ons_hud_rank[player] = rank;
    void_log("[modes] Onslaught HUD player %u waves left %u rank %u score %u", player, wave, rank, score);
}

static void ons_hud(uint32_t hud)
{
    if (!ons_playing()) return;
    if (!ons_ready) ons_reset();
    if (!ons_ready) return;
    if (hud && void_vm_readable(hud, 0x2c8)) {
        unsigned player = MEM32(hud + 0x2c4);
        if (player < 2) ons_dials[player] = read_ptr(hud + 0x2b4);
    }
    for (unsigned player = 0; player < 2; ++player) ons_hud_player(player);
}
