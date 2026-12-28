/* Brake help before corners, as in Real Racing 3, for the immersive layout: where it sees the corners.
 * The game keeps a driver of its own (SSAI) for every car, the player's too, and lets it plan the way ahead all the time: on
 * each tick the driver takes the track's racing line from the car's own place on, 70 m long in 20 points, along the route
 * that is open now. That line is read here, once per frame inside Present (the machine is held there); the speed for its
 * corners is worked out in ss_brake.h. Nothing is written into the game: the help goes out as brake and gas of the touch
 * controls (void_input_brake_help). */
#include "host.h"
#include "ss_brake.h"
#include <string.h>
#include <stdio.h>

#define LINE 20u
enum { FOLLOW_LINE = 0xBC1814, POINT = 40, SPEED = 5624 };
extern void void_input_brake_help(float amount);
extern float void_input_brake_steer(void);
extern int void_input_brake_level(void);   /* 0 off, 1 light, 2 normal, 3 strong, 4 release gas */
extern void void_input_brake_sample(float out[3]);
extern void void_input_controller(uint32_t, float, float, float, float, float, float);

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

/* cScoreDrifting owns the game's drift interval, including small angles while it settles. */
static int score_drift(uint32_t world)
{
    uint32_t player = u32(u32(world + 0x14) + 0xD0);
    if (player >= 8) return -1;
    uint32_t score = u32(world + 0xEC + 4 * player), count = u32(score + 4), list = u32(score + 8);
    if (!score || !list || count > 32) return -1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t item = u32(list + 4 * i);
        if (u32(item) == 0xC22EB8u && void_vm_readable(item, 0x64)) return MEM8(item + 0x40) != 0;
    }
    return -1;
}

/* The line ahead, copied while the driver follows it. When he would rather drift, or the car is in the air, he lays no line:
 * the copy still has the rest of the 70 m, and the car's place on it is looked up. */
static float line[LINE][2], heights[LINE];
static int have;
static uint64_t line_ns;
static int nearest;
static int line_of(uint32_t plan, float x, float y, float z, const float move[2], float *height, float heading[2], uint64_t now)
{
    uint32_t actions = u32(plan + 0x18), count = u32(plan + 0x10), current = u32(plan + 0x0C);
    for (uint32_t i = 0; i < count && i < 8; ++i) {
        uint32_t action = u32(actions + 4 * i), p = action + 32;
        if (action != current || u32(action) != FOLLOW_LINE || !void_vm_readable(action, 32 + LINE * POINT)) continue;
        float dx = MEMF(p + POINT) - MEMF(p), dz = MEMF(p + POINT + 8) - MEMF(p + 8);
        if (!(dx * move[0] + dz * move[1] > .5f * hypotf(dx, dz) * hypotf(move[0], move[1]))) break;
        for (uint32_t k = 0; k < LINE; ++k, p += POINT) { line[k][0] = MEMF(p); heights[k] = MEMF(p + 4); line[k][1] = MEMF(p + 8); }
        have = 1; line_ns = now;
    }
    if (now - line_ns > UINT64_C(2000000000)) have = 0;
    float best = 15.0f * 15.0f;
    int at = -1;
    for (int k = 0; have && k + 1 < (int)LINE; ++k) {
        float dx = line[k][0] - x, dz = line[k][1] - z, d = dx * dx + dz * dz;
        if (isfinite(heights[k]) && fabsf(y - heights[k]) <= 4 && d < best) { best = d; at = k; }
    }
    if (at < 0) return have = 0;
    *height = heights[at];
    nearest = at;
    heading[0] = line[at + 1][0] - line[at][0]; heading[1] = line[at + 1][1] - line[at][1];
    return 1;
}

static const float ss_brake_numbers[SS_NUMBERS] = {60, 45, 30, 85, 62, 45, 7, 3, 14, .35f, .35f, .75f, .6f, .4f};

/* Explicit diagnostic file only: first line is the launch speed in mph, then seconds, steer, LT, RT, help.
 * Steering 2 follows the current line. The final row ends the run; at most four minutes, never a menu driver. */
static struct {
    float time[512], steer[512], lt[512], rt[512], speed;
    int level[512], count, at, checked, active, position, gas;
    float point[3];
    uint64_t start, armed;
} test;

static void test_drive(uint64_t now, float speed, float x, float z, const float nose[2])
{
    if (!test.checked) {
        char path[1024]; test.checked = 1;
        if (snprintf(path, sizeof path, "%s/brake-drive", void_data_dir()) >= (int)sizeof path) return;
        FILE *file = fopen(path, "r");
        if (!file) return;
        if (fscanf(file, "%f", &test.speed) == 1 && isfinite(test.speed) && test.speed >= 0 && test.speed <= 160) {
            int i = 0, got = 0;
            while (i < 512 && (got = fscanf(file, "%f %f %f %f %d", &test.time[i], &test.steer[i], &test.lt[i], &test.rt[i], &test.level[i])) == 5) {
                if (!isfinite(test.time[i]) || !isfinite(test.steer[i]) || !isfinite(test.lt[i]) || !isfinite(test.rt[i]) ||
                    test.time[i] < 0 || test.time[i] > 240 || (i && test.time[i] <= test.time[i-1]) ||
                    (fabsf(test.steer[i]) > 1 && test.steer[i] != 2) || test.lt[i] < 0 || test.lt[i] > 1 ||
                    test.rt[i] < 0 || test.rt[i] > 1 || test.level[i] < 0 || test.level[i] > 4) break;
                ++i;
            }
            if (i > 1 && test.time[0] == 0 && got == EOF) { test.count = i; test.active = 1; }
        }
        fclose(file);
        if (test.active && snprintf(path, sizeof path, "%s/brake-point", void_data_dir()) < (int)sizeof path) {
            file = fopen(path, "r");
            if (file) {
                if (fscanf(file, "%f %f %f", &test.point[0], &test.point[1], &test.point[2]) == 3 &&
                    isfinite(test.point[0]) && isfinite(test.point[1]) && isfinite(test.point[2]) && test.point[2] > 0 && test.point[2] <= 25)
                    test.position = 1;
                else test.active = 0;
                fclose(file);
            }
        }
        test.gas = 1;
        void_log("[brake-drive] rows=%d launch_mph=%.1f", test.count, test.speed);
    }
    if (!test.active) return;
    if (!test.armed) test.armed = now;
    float mph = speed / .44704f;
    int ready = test.position ? hypotf(x - test.point[0], z - test.point[1]) <= test.point[2] && mph >= 90 : mph >= test.speed;
    if (!test.start && ready) {
        test.start = now; void_log("[brake-drive] start t=%.6f mph=%.3f", (double)now * 1e-9, speed / .44704f);
    }
    float elapsed = test.start ? (float)(now - test.start) * 1e-9f : 0;
    while (test.at + 1 < test.count && elapsed >= test.time[test.at+1]) ++test.at;
    if (test.at == test.count - 1 || now - test.armed > UINT64_C(240000000000)) {
        void_input_controller(0, 0, 0, 0, 0, 0, 0); test.active = 0;
        void_log("[brake-drive] complete t=%.3f mph=%.2f", elapsed, speed / .44704f);
        return;
    }
    float steer = test.start ? test.steer[test.at] : 2;
    if (steer == 2) {
        int target = nearest + 6 < (int)LINE ? nearest + 6 : (int)LINE - 1;
        float dx = line[target][0] - x, dz = line[target][1] - z;
        float angle = have ? atan2f(nose[0] * dz - nose[1] * dx, nose[0] * dx + nose[1] * dz) : 0;
        steer = fmaxf(-1, fminf(1, angle * 2));
    }
    int at = test.at;
    if (test.position && !test.start) {
        if (mph > 102) test.gas = 0;
        else if (mph < 98) test.gas = 1;
    }
    void_input_controller((uint32_t)(test.start ? test.level[at] : 0) << 20, steer, 0, 0, 0,
        test.start ? test.lt[at] : 0, test.start ? test.rt[at] : test.position ? test.gas : 1);
}

/* driving: the player drives a race that runs: no countdown, no pause, no finish, no wreck. log: userdata/menu-debug. */
void ss_brake_update(uint32_t world, int driving, int log)
{
    static ss_brake_state state;
    static float last[2];
    static uint64_t last_ns;
    static int was;
    static uint32_t last_world, last_plan;
    static float previous_line[3], previous_height;
    static int previous_valid;
    if (!driving && test.checked) {
        if (test.active) void_input_controller(0, 0, 0, 0, 0, 0, 0);
        memset(&test, 0, sizeof test);
    }
    if (world != last_world) {
        memset(&state, 0, sizeof state); memset(&test, 0, sizeof test);
        last_ns = 0; have = 0; previous_valid = 0; last_plan = 0; last_world = world;
    }
    int level = driving ? void_input_brake_level() : 0;
    uint32_t plan = 0, input = driving && (level || log) ? input_of(world, &plan) : 0;
    static float amount;
    float corner[2] = {0}, speed = 0;
    if (input) {
        float x = MEMF(input + 8), y = MEMF(input + 12), z = MEMF(input + 16), height = 0, ahead[2] = {0};
        uint64_t now = void_monotonic_ns();
        if (plan != last_plan) { have = 0; memset(&state, 0, sizeof state); last_plan = plan; }
        float dt = last_ns ? (float)(now - last_ns) * 1e-9f : 0, move[2] = {x - last[0], z - last[1]};
        speed = MEMF(input + SPEED) * .44704f;
        if (last_ns && speed > 5 && dt < .1f && hypotf(move[0], move[1]) < .02f) return;   /* a picture without a tick of the game between */
        int valid = dt > 0 && dt < .25f && isfinite(speed) && hypotf(move[0], move[1]) < 20 && line_of(plan, x, y, z, move, &height, ahead, now);
        float nose[2] = {MEMF(input + 56), MEMF(input + 64)};
        if (log) { test_drive(now, speed, x, z, nose); level = void_input_brake_level(); }
        int drifting = score_drift(world);
        if (valid && drifting != 1)
            amount = ss_brake_step(&state, ss_brake_numbers, line, LINE, x, z, speed, move, (float[2]){MEMF(input + 56), MEMF(input + 64)}, ahead, y - height, void_input_brake_steer(), dt, level, corner);
        else { memset(&state, 0, sizeof state); if (!valid) have = 0; amount = 0; }
        void_input_brake_help(amount);
        if (log) {
            float controls[3], angle = atan2f(nose[0] * move[1] - nose[1] * move[0], nose[0] * move[0] + nose[1] * move[1]) * 57.29578f;
            void_input_brake_sample(controls);
            int raw_valid = isfinite(line[0][0]) && isfinite(heights[0]) && isfinite(line[0][1]);
            int jump = raw_valid && previous_valid && (hypotf(line[0][0] - previous_line[0], line[0][1] - previous_line[2]) > 5 ||
                fabsf(y - heights[0] - previous_height) > 2);
            char ys[320]; int used = 0;
            for (unsigned k = 0; k < LINE && used < (int)sizeof ys - 1; ++k) {
                int wrote = snprintf(ys + used, sizeof ys - used, "%s%.2f", k ? "," : "", heights[k]);
                if (wrote < 0 || wrote >= (int)sizeof ys - used) break;
                used += wrote;
            }
            void_log("[brake-frame] t=%.6f xyz=%.3f,%.3f,%.3f mph=%.3f steer=%.3f lt=%.3f rt=%.3f level=%d help=%.3f need=%.3f wide=%.3f corner=%.3f,%.3f valid=%d jump=%d line=%d,%.3f,%.3f,%.3f dy=%.3f slip=%.3f ys=%s drift=%d",
                (double)now * 1e-9, x, y, z, speed / .44704f, controls[0], controls[1], controls[2], level, amount, state.need, state.wide,
                corner[0], corner[1] / .44704f, valid, jump, nearest, line[nearest][0], heights[nearest], line[nearest][1], y - height, angle, ys, drifting);
            if (raw_valid) { previous_line[0] = line[0][0]; previous_line[1] = heights[0]; previous_line[2] = line[0][1]; previous_height = y - heights[0]; }
            previous_valid = raw_valid;
        }
        last[0] = x; last[1] = z; last_ns = now;
    } else { memset(&state, 0, sizeof state); last_ns = 0; have = 0; amount = 0; }
    void_input_brake_help(amount);
    if (log && was != (amount > 0)) void_log("[brake] help %s at %.0f mph, corner for %.0f mph in %.0f m, needs %.0f m/s2, wide %.0f",
        amount > 0 ? "on" : "off", speed / .44704f, corner[1] / .44704f, corner[0], state.need, state.wide);
    was = amount > 0;
}
