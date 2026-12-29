/* What the touch controls of a race need to know about the game: is the start countdown on, would a press of a power
 * play button trigger one now, who drives the player's car, and where the game shows its own power play icons and the
 * power bar under the car. Read once per frame inside Present
 * (the machine is held there), handed to the UI thread as plain numbers. Only the camera update consumes a replay tap. */
#include "host.h"
#include <jni.h>
#include <pthread.h>
#include <math.h>
#include <string.h>

/* 16: two players on one screen, menus included; 32: left and right halves; 64: a second pad came; 128: it is player 1's */
enum { RACE = 1, COUNTDOWN = 2, POWER1 = 4, POWER2 = 8, SPLIT_SHIFT = 4, RUN_SHIFT = 8 };
extern int ss_split_state(void); /* ss_ui_touch.c */
extern int ss_modes_onslaught_playing(void);
extern void ss_modes_onslaught_debug(uint32_t world);
extern void ss_brake_update(uint32_t world, int driving, int log); /* ss_brake.c */
#define ICONS 12u

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint32_t flags, count, driver, onslaught; float icon[ICONS][5], bar[2][4], replay[4]; } state;

static uint32_t u32(uint32_t address)
{
    return address && address < GUEST_USER_TOP - 4u && void_vm_readable(address, 4) ? MEM32(address) : 0;
}

#include "ss_replay.inc"

JNIEXPORT void JNICALL Java_org_splitsecond_port_DrivingControls_nativeInstantReplay(JNIEnv *env, jclass type, jint token)
{
    (void)env; (void)type;
    pthread_mutex_lock(&lock);
    replay_tap((uint32_t)token);
    pthread_mutex_unlock(&lock);
}

/* Which button belongs to a game icon (0055E010): 0, 6, 9, 11 are blue = level 1; 1 to 5, 7, 10, 12 red = level 2;
 * 8 is the two-coloured one, both levels hit the same target. */
static unsigned icon_levels(uint32_t type)
{
    if (type > 12) return 0;
    return type == 8 ? 3 : (1u << type) & ((1u << 0) | (1u << 6) | (1u << 9) | (1u << 11)) ? 1 : 2;
}

static uint32_t player_component(uint32_t world, uint32_t slot)
{
    uint32_t session = u32(world + 0x14), logic = u32(world + 0xE4), player = u32(session + 0xD0);
    if (!session || !logic || slot >= 0x1D || player >= u32(logic + 0x18) || player >= 32) return 0;
    uint32_t cars = u32(logic + 0x1C), car = cars ? u32(cars + player * 4) : 0;
    return car ? u32(car + 0xA4 + slot * 4) : 0;
}

/* 004C3DD0 draws the helicopter prompt from the player's Nemesis output,
 * independently of track power plays. The first live row determines its colour. */
static unsigned counter_ready(uint32_t world)
{
    uint32_t comp = player_component(world, u32(0xD03970));
    if (!comp || u32(comp) != 0xBA6BA8u) return 0;
    uint32_t out = u32(comp + 0x2C);
    if (!out || !void_vm_readable(out, 0x40e) || !MEM8(out + 0x40c) || MEM8(out + 0x40d)) return 0;
    for (unsigned i = 0; i < 32; ++i) {
        uint32_t row = out + 12 + i * 32;
        if (MEMF(row + 0x1C) > 0) return MEM32(row + 0x10) == 8 ? 2 : 1;
    }
    return 0;
}

/* cTriggeredPowerPlay (slot D03C70 of a car, vtable BA7974) lists on every tick what the player's car can set off:
 * output +1904h entries (at most 8) of 660 bytes from +450h, level at +290h of each. 004352B0 adds an entry only when
 * the power bar covers the level, the level is allowed, the track is driven the right way and a target is hit; a press
 * then takes one of these entries. The list is empty for a moment while the tick rebuilds it. */
static unsigned levels_ready(uint32_t world)
{
    uint32_t component = player_component(world, u32(0xD03C70));
    if (!component || u32(component) != 0xBA7974u) return 0;
    uint32_t list = u32(component + 0x2C), count = list ? u32(list + 6384) : 0;
    unsigned ready = 0;
    if (count > 8) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t level = u32(list + 1104 + 660 * i + 656);
        ready |= level == 1 ? 1 : level == 2 || level == 3 ? 2 : 0;
    }
    return ready;
}

/* The player's HUD holds twelve icons (cHud2DPPHighlight): rectangle in back buffer pixels at +0, size of the buffer
 * at +10h, in use +1Ch, freshness +28h (10 when placed, one less per frame), type +3Ch. The hexagon fills 256 of the
 * 350 units of its movie. */
static uint32_t icons(float out[ICONS][5])
{
    uint32_t renderer = u32(0xD5A1C4), hud = renderer ? u32(renderer + 0x20 + 0x0C) : 0, list = hud ? u32(hud + 664) : 0, count = 0;
    if (!list || !void_vm_readable(hud + 4, 1) || !MEM8(hud + 4)) return 0;
    for (uint32_t i = 0; i < ICONS; ++i) {
        uint32_t icon = u32(list + 32 + 4 * i);
        if (!icon || !void_vm_readable(icon, 64) || !MEM8(icon + 28) || MEM32(icon + 40) < 9) continue;
        unsigned levels = icon_levels(MEM32(icon + 60));
        float width = (float)MEM32(icon + 16), height = (float)MEM32(icon + 20);
        float x = (MEMF(icon) + MEMF(icon + 8)) * .5f, y = (MEMF(icon + 4) + MEMF(icon + 12)) * .5f;
        float half = (MEMF(icon + 8) - MEMF(icon)) * .5f * (256.0f / 350.0f);
        if (!levels || !(width > 0) || !(height > 0) || !isfinite(x) || !isfinite(y) || !(half > 0)) continue;
        float *to = out[count++];
        to[0] = (float)levels; to[1] = x / width; to[2] = y / height; to[3] = half / width; to[4] = half / height;
    }
    return count;
}

/* The ring with place, lap and power bar under the car (cPowerBarComponent, +300 of the HUD) is a movie on a flat
 * rectangle in the world: its four corners stand at +68 of the placement (+96), in the order left, right, left, right of
 * the picture. The view's matrix (+408) puts them on the screen as 004C79C0 does for the icons. The bar is the lower arc
 * of the ring in three thirds: level 1 costs one of the two blue ones, level 2 needs the red one on the right too.
 * In the bumper view (2 at +168 of the placement) the same movie is a flat strip in front of the car.
 * out: centre and half size of the blue and of the red part, as parts of the screen. */
static const float bar_parts[2][2][4] = {   /* left, right, top, bottom in the movie, measured on screenshots */
    {{.26f, .61f, .0f, .58f}, {.61f, .77f, .0f, .50f}},
    {{.18f, .625f, .60f, .83f}, {.625f, .86f, .60f, .83f}}};
static int bar(float out[2][4], float corner[4][2], int onslaught)
{
    uint32_t renderer = u32(0xD5A1C4), hud = renderer ? u32(renderer + 0x20 + 0x0C) : 0, views = u32(0xD596A0);
    if (!hud || !void_vm_readable(hud + 4, 1) || !MEM8(hud + 4) || !views || !void_vm_readable(views, 104 + 756)) return 0;
    uint32_t part = u32(hud + (onslaught ? 0x128 : 0x12c)), movie = part ? u32(part + 8) : 0;
    if (!movie || !void_vm_readable(movie + 116, 1) || !MEM8(movie + 116)) return 0;
    /* Onslaught groups position, score and waves on the dials quad (5649B6).
     * Include the charge arc immediately below them in the same tap target. */
    uint32_t place = onslaught ? part + 0x13c : u32(part + 96);
    if (!place || !void_vm_readable(place, 172)) return 0;
    if (onslaught) {
        if (u32(part) != 0xBD0740u || movie != u32(hud + 0x2b4) ||
            !void_vm_readable(part + 0x200, 1) || MEM8(part + 0x200)) return 0;
    } else if (u32(part) != 0xBD102Cu || !void_vm_readable(part + 144, 1) || !MEM8(part + 144)) return 0;
    uint32_t m = views + 104 + 408, port = views + 24 + 20;
    static const float dials[2][4] = {{.25f,.5f,.40f,.74f},{.5f,.75f,.40f,.74f}};
    const float (*parts)[4] = onslaught ? dials : bar_parts[MEM32(place + 168) == 2];
    uint32_t quad = place + (onslaught ? 4 : 68);
    float at[4][3];
    for (unsigned i = 0; i < 4; ++i) for (unsigned k = 0; k < 3; ++k) at[i][k] = MEMF(quad + 16 * i + 4 * k);
    for (unsigned p = 0; p < 3; ++p) {   /* the two parts, then the whole movie for the log */
        float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
        for (unsigned i = 0; i < 4; ++i) {
            float u = p < 2 ? parts[p][i & 1] : (float)(i & 1), v = p < 2 ? parts[p][2 + (i >> 1)] : (float)(i >> 1), w[3], clip[4];
            for (unsigned k = 0; k < 3; ++k)
                w[k] = (at[0][k] * (1 - u) + at[1][k] * u) * (1 - v) + (at[2][k] * (1 - u) + at[3][k] * u) * v;
            for (unsigned k = 0; k < 4; ++k)
                clip[k] = MEMF(m + 4 * k) * w[0] + MEMF(m + 16 + 4 * k) * w[1] + MEMF(m + 32 + 4 * k) * w[2] + MEMF(m + 48 + 4 * k);
            if (!(clip[3] > .01f)) return 0;
            float x = MEMF(port) + (clip[0] / clip[3] + 1) * .5f * MEMF(port + 8), y = MEMF(port + 4) + (1 - clip[1] / clip[3]) * .5f * MEMF(port + 12);
            if (!isfinite(x) || !isfinite(y)) return 0;
            if (p == 2) { corner[i][0] = x; corner[i][1] = y; }
            left = fminf(left, x); right = fmaxf(right, x); top = fminf(top, y); bottom = fmaxf(bottom, y);
        }
        if (p < 2) { out[p][0] = (left + right) * .5f; out[p][1] = (top + bottom) * .5f; out[p][2] = (right - left) * .5f; out[p][3] = (bottom - top) * .5f; }
    }
    return 1;
}

/* 1 = the player's car takes its input from the game's own driver: after the finish, in a wreck, with the AI cheat
 * (004BD180 writes one byte per local player). */
static uint32_t other_driver(uint32_t world)
{
    uint32_t input = u32(world + 0x134);
    return input && void_vm_readable(input + 16, 1) ? MEM8(input + 16) != 0 : 0;
}

/* scene: ss_touch_scene_guest, 9 = driving, 7 = the pause menu over it. logic_state: vtable of the race state.
 * often: log the place of the bar every 120 frames (userdata/menu-debug). */
void ss_race_publish(int scene, uint32_t logic_state, int often)
{
    static uint32_t run, last_world, last_state, held[2], last_driver, frames;
    static unsigned last_ready;
    uint32_t world = u32(0xD5A1C8), flags = 0, count = 0, driver = 0;
    int driving = 0, onslaught = 0;
    float list[ICONS][5], parts[2][4] = {{0}}, corner[4][2] = {{0}};
    if (scene) {
        int countdown = logic_state == 0xBAA0C4u;   /* cGameStateRaceGridCountDown */
        if (world != last_world || (countdown && last_state != logic_state)) {
            ++run;
            held[0] = held[1] = 0;
        }
        last_world = world; last_state = logic_state;
        flags = RACE | (countdown ? COUNTDOWN : 0);
        if (scene == 9) {
            driver = other_driver(world);
            driving = !driver && logic_state == 0xBAA08Cu;   /* cGameStateRace, not its countdown, finish or replay */
            onslaught = driving && ss_modes_onslaught_playing();
            count = icons(list);
            unsigned ready = onslaught ? counter_ready(world) : levels_ready(world);
            for (unsigned l = 0; l < 2; ++l) {   /* three frames bridge the moment the list is being rebuilt */
                if (onslaught) held[l] = (ready >> l) & 1u;
                else if (ready & 1u << l) held[l] = 3;
                else if (held[l]) --held[l];
                if (held[l]) flags |= POWER1 << l;
            }
            unsigned now = flags & (POWER1 | POWER2);
            if (now != last_ready) void_log("[race] power play ready: level 1 %s, level 2 %s, icons %u",
                now & POWER1 ? "yes" : "no", now & POWER2 ? "yes" : "no", count);
            last_ready = now;
            if (driver != last_driver) void_log("[race] the player's car is driven by %s", driver ? "the game" : "the player");
            last_driver = driver;
            if (!bar(parts, corner, onslaught)) memset(parts, 0, sizeof parts);
            if (often && onslaught) ss_modes_onslaught_debug(world);
            if (often && onslaught && frames % 30 == 0)
                void_log("[race] Onslaught ready=%u icons=%u first=%u %.3f,%.3f bar=%.3f,%.3f %.3f,%.3f",
                    ready, count, count ? (unsigned)list[0][0] : 0u,
                    count ? list[0][1] : 0.f, count ? list[0][2] : 0.f,
                    parts[0][0], parts[0][1], parts[1][0], parts[1][1]);
            if (often && ++frames % 120 == 0)
                void_log("[race] bar movie %.3f,%.3f %.3f,%.3f %.3f,%.3f %.3f,%.3f blue %.3f,%.3f red %.3f,%.3f", corner[0][0], corner[0][1], corner[1][0],
                    corner[1][1], corner[2][0], corner[2][1], corner[3][0], corner[3][1], parts[0][0], parts[0][1], parts[1][0], parts[1][1]);
        }
    } else { last_world = last_state = 0; held[0] = held[1] = 0; last_ready = 0; last_driver = 0; }
    ss_brake_update(world, driving, often);
    pthread_mutex_lock(&lock);
    state.flags = flags | run << RUN_SHIFT;
    replay_publish(world, scene == 9 && logic_state == 0xBAA08Cu, state.replay);
    state.count = count; state.driver = driver; state.onslaught = onslaught;
    memcpy(state.bar, parts, sizeof parts);
    if (count) memcpy(state.icon, list, count * sizeof list[0]);
    pthread_mutex_unlock(&lock);
}

/* Returns the flags with the number of the race above them; icons: [0] = count, then five numbers each: levels, centre
 * and half size as parts of the screen; after the last icon the blue and the red part of the power bar, centre and half
 * size (0 = not on the screen), driver, replay offer serial (0 = hidden) and its centre and half size,
 * followed by whether the player is driving in Onslaught. */
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeRaceState(JNIEnv *env, jclass type, jfloatArray out)
{
    (void)type;
    extern int void_android_display_size(int *, int *);
    extern void void_input_screen_size(int *, int *);
    jfloat values[1 + ICONS * 5 + 8 + 1 + 5 + 1] = {0}, *bars = values + 1 + ICONS * 5;
    int w = 0, h = 0, sw = 0, sh = 0;
    pthread_mutex_lock(&lock);
    uint32_t flags = state.flags;
    values[0] = (jfloat)state.count;
    memcpy(values + 1, state.icon, state.count * sizeof state.icon[0]);
    memcpy(bars, state.bar, sizeof state.bar);
    bars[8] = (jfloat)state.driver;
    bars[9] = (jfloat)replay_token;
    if (replay_token) memcpy(bars + 10, state.replay, sizeof state.replay);
    bars[14] = (jfloat)state.onslaught;
    pthread_mutex_unlock(&lock);
    void_input_screen_size(&w, &h);
    if (w > 0 && h > 0 && void_android_display_size(&sw, &sh)) {   /* bars beside or above the picture, as in nativeUiTouch */
        float scale = fminf((float)sw / (float)w, (float)sh / (float)h);
        float dw = floorf((float)w * scale) / (float)sw, dh = floorf((float)h * scale) / (float)sh;
        for (float *v = values + 1; v < values + 1 + (int)values[0] * 5; v += 5) {
            v[1] = v[1] * dw + (1 - dw) / 2; v[2] = v[2] * dh + (1 - dh) / 2;
            v[3] *= dw; v[4] *= dh;
        }
        for (float *v = bars; v < bars + 8; v += 4) if (v[2] > 0) {
            v[0] = v[0] * dw + (1 - dw) / 2; v[1] = v[1] * dh + (1 - dh) / 2;
            v[2] *= dw; v[3] *= dh;
        }
        if (bars[9]) {
            bars[10] = bars[10] * dw + (1 - dw) / 2; bars[11] = bars[11] * dh + (1 - dh) / 2;
            bars[12] *= dw; bars[13] *= dh;
        }
    }
    if (out && (*env)->GetArrayLength(env, out) >= (jsize)(sizeof values / sizeof *values))
        (*env)->SetFloatArrayRegion(env, out, 0, sizeof values / sizeof *values, values);
    return (jint)(flags | (uint32_t)ss_split_state() << SPLIT_SHIFT);
}
