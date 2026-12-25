/* Brake help before corners, as in Real Racing 3, for the immersive layout: where it sees the corners.
 * The game keeps a driver of its own (SSAI) for every car, the player's too, and lets it plan the way ahead all the time: on
 * each tick the driver takes the track's racing line from the car's own place on, 70 m long in 20 points, along the route
 * that is open now. That line is read here, once per frame inside Present (the machine is held there); the speed for its
 * corners is worked out in ss_brake.h. Nothing is written into the game: the help goes out as brake and gas of the touch
 * controls (void_input_brake_help). */
#include "host.h"
#include "ss_brake.h"
#include <string.h>

#define LINE 20u
enum { FOLLOW_LINE = 0xBC1814, POINT = 40, SPEED = 5624 };
extern void void_input_brake_help(float amount);
extern float void_input_brake_steer(void);
extern int void_input_brake_level(void);   /* 0 off or not this layout, 1 light, 2 normal, 3 strong */

static uint32_t u32(uint32_t address)
{
    return address && address < GUEST_USER_TOP - 4u && void_vm_readable(address, 4) ? MEM32(address) : 0;
}

/* The player's place in the driver's plan and its line ahead: SSAI::cAIManager at +BCh of the world, a list of drivers in the order of the cars
 * (+18h), the driver's plan (first of +18h), its actions (+18h, +10h of them) and its input (+1Ch). "Follow the racing
 * line" is the action with the line. While the driver would rather drift here, the line stays as it was and the car runs
 * along it, so the car's place on it is looked up; the drift's own points only say where to aim the nose. */
static uint32_t input_of(uint32_t world, uint32_t *plan)
{
    uint32_t manager = u32(world + 0xBC), player = u32(u32(world + 0x14) + 0xD0), drivers = u32(manager + 0x18);
    if (!drivers || player >= u32(manager + 0x14) || player >= 32) return 0;
    *plan = u32(u32(u32(drivers + 4 * player) + 0x18));
    uint32_t input = *plan ? u32(*plan + 0x1C) : 0;
    return input && void_vm_readable(input, SPEED + 24) ? input : 0;
}

/* The line ahead, copied while the driver follows it. When he would rather drift, or the car is in the air, he lays no line:
 * the copy still has the rest of the 70 m, and the car's place on it is looked up. */
static float line[LINE][2], heights[LINE];
static int have;
static int line_of(uint32_t plan, float x, float z, const float move[2], float *height, float heading[2])
{
    uint32_t actions = u32(plan + 0x18), count = u32(plan + 0x10), now = u32(plan + 0x0C);
    for (uint32_t i = 0; i < count && i < 8; ++i) {
        uint32_t action = u32(actions + 4 * i), p = action + 32;
        if (action != now || u32(action) != FOLLOW_LINE || !void_vm_readable(action, 32 + LINE * POINT)) continue;
        float dx = MEMF(p + POINT) - MEMF(p), dz = MEMF(p + POINT + 8) - MEMF(p + 8);
        if (!(dx * move[0] + dz * move[1] > .5f * hypotf(dx, dz) * hypotf(move[0], move[1]))) break;
        for (uint32_t k = 0; k < LINE; ++k, p += POINT) { line[k][0] = MEMF(p); heights[k] = MEMF(p + 4); line[k][1] = MEMF(p + 8); }
        have = 1;
    }
    float best = 15.0f * 15.0f;
    int at = -1;
    for (int k = 0; have && k + 1 < (int)LINE; ++k) {
        float dx = line[k][0] - x, dz = line[k][1] - z, d = dx * dx + dz * dz;
        if (d < best) { best = d; at = k; }
    }
    if (at < 0) return have = 0;
    *height = heights[at];
    heading[0] = line[at + 1][0] - line[at][0]; heading[1] = line[at + 1][1] - line[at][1];
    return 1;
}

static const float ss_brake_numbers[SS_NUMBERS] = {60, 45, 30, 85, 62, 45, 7, 3, 14, .35f, .35f, .75f, .6f, .4f};

/* driving: the player drives a race that runs: no countdown, no pause, no finish, no wreck. log: userdata/menu-debug. */
void ss_brake_update(uint32_t world, int driving, int log)
{
    static ss_brake_state state;
    static float last[2];
    static uint64_t last_ns;
    static int was;
    int level = driving ? void_input_brake_level() : 0;
    uint32_t plan = 0, input = level ? input_of(world, &plan) : 0;
    static float amount;
    float corner[2] = {0}, speed = 0;
    if (input) {
        float x = MEMF(input + 8), y = MEMF(input + 12), z = MEMF(input + 16), height = 0, ahead[2] = {0};
        uint64_t now = void_monotonic_ns();
        float dt = last_ns ? (float)(now - last_ns) * 1e-9f : 0, move[2] = {x - last[0], z - last[1]};
        speed = MEMF(input + SPEED) * .44704f;
        if (speed > 5 && dt < .1f && hypotf(move[0], move[1]) < .02f) return;   /* a picture without a tick of the game between */
        if (dt > 0 && dt < .25f && isfinite(speed) && hypotf(move[0], move[1]) < 20 && line_of(plan, x, z, move, &height, ahead))
            amount = ss_brake_step(&state, ss_brake_numbers, line, LINE, x, z, speed, move, (float[2]){MEMF(input + 56), MEMF(input + 64)}, ahead, y - height, void_input_brake_steer(), dt, level, corner);
        else { memset(&state, 0, sizeof state); have = 0; amount = 0; }
        last[0] = x; last[1] = z; last_ns = now;
    } else { memset(&state, 0, sizeof state); last_ns = 0; have = 0; amount = 0; }
    void_input_brake_help(amount);
    if (log && was != (amount > 0)) void_log("[brake] help %s at %.0f mph, corner for %.0f mph in %.0f m, needs %.0f m/s2, wide %.0f",
        amount > 0 ? "on" : "off", speed / .44704f, corner[1] / .44704f, corner[0], state.need, state.wide);
    was = amount > 0;
}
