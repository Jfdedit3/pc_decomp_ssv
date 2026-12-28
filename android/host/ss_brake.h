/* Brake help before corners: how hard must the car brake now to take the corners of the line ahead. Pure numbers, no game
 * and no Android in here, so the check on the PC runs this very code (android/app/test_brake.py). Metres, seconds, m/s. */
#pragma once
#include <math.h>

#define SS_BRAKE_LEG 3          /* a corner is measured over two legs of three points, about 11 m each: a kink is none */

/* line: n points of the way ahead, in driving order, 3 to 4 m apart; car: where the car is, speed: how fast.
 * Returns the deceleration needed, 0 = every corner ahead is slow enough; corner (may be 0): distance to that corner and
 * the speed for it. */
static inline float ss_brake_need(const float (*line)[2], int n, float x, float z, float speed, float grip, float corner[2])
{
    int at = 0;
    float best = 1e18f, way = 0, need = 0;
    for (int i = 0; i < n; ++i) {
        float dx = line[i][0] - x, dz = line[i][1] - z, d = dx * dx + dz * dz;
        if (d < best) { best = d; at = i; }
    }
    if (corner) corner[0] = corner[1] = 0;
    if (!(best < 15.0f * 15.0f)) return 0;                       /* off the line: nothing is known about the way ahead */
    for (int i = at + 1; i + SS_BRAKE_LEG < n; ++i) {
        float step = hypotf(line[i + SS_BRAKE_LEG][0] - line[i + SS_BRAKE_LEG - 1][0], line[i + SS_BRAKE_LEG][1] - line[i + SS_BRAKE_LEG - 1][1]);
        if (!(step > .2f && step < 5)) break;                    /* end of the line */
        way += hypotf(line[i][0] - line[i - 1][0], line[i][1] - line[i - 1][1]);
        if (i - at < SS_BRAKE_LEG + 1) continue;                 /* the first metres only bring the line to the car */
        float ax = line[i][0] - line[i - SS_BRAKE_LEG][0], az = line[i][1] - line[i - SS_BRAKE_LEG][1];
        float bx = line[i + SS_BRAKE_LEG][0] - line[i][0], bz = line[i + SS_BRAKE_LEG][1] - line[i][1];
        float a = hypotf(ax, az), b = hypotf(bx, bz);
        if (!(a > 1) || !(b > 1)) continue;
        float turn = fabsf(atan2f(ax * bz - az * bx, ax * bx + az * bz));
        if (turn < .05f) continue;
        float hold = grip * (a + b) * .5f / turn, left = fmaxf(way - a * .5f, 12.0f), pull = (speed * speed - hold) / (2 * left);
        if (pull > need) { need = pull; if (corner) { corner[0] = way; corner[1] = sqrtf(hold); } }
    }
    return need;
}

/* Does the car run off the line: the pull to the side (m/s2) that would bring it from the way it really goes (move) to the
 * place of the line that it reaches in `ahead` seconds. A car that takes the corner stays low, one that is too fast for the
 * steering it gets climbs about a second before it meets the wall. */
static inline float ss_brake_wide(const float (*line)[2], int n, float x, float z, float speed, const float move[2], float ahead)
{
    int at = 0;
    float best = 1e18f, way = 0, far = fmaxf(12, fminf(35, ahead * speed)), m = hypotf(move[0], move[1]);
    for (int i = 0; i < n; ++i) {
        float dx = line[i][0] - x, dz = line[i][1] - z, d = dx * dx + dz * dz;
        if (d < best) { best = d; at = i; }
    }
    while (at + 1 < n && way < far) {
        float step = hypotf(line[at + 1][0] - line[at][0], line[at + 1][1] - line[at][1]);
        if (!(step > .2f && step < 5)) break;                    /* end of the line */
        way += step; ++at;
    }
    float dx = line[at][0] - x, dz = line[at][1] - z, d = hypotf(dx, dz);
    if (!(best < 15.0f * 15.0f) || !(d > 5) || !(m > .05f) || way < far * .6f) return 0;
    if (move[0] * dx + move[1] * dz < .2f * m * d) return 0;     /* behind or beside: another road */
    return 2 * fabsf(move[0] * dz - move[1] * dx) / (m * d * d) * speed * speed;
}

/* 60 mph: the game's own drivers never go slower for a corner either. */
#define SS_BRAKE_SLOW 26.8f

/* The help as a state from frame to frame. */
typedef struct { float need, wide, quiet; int on; } ss_brake_state;

/* Three strengths each, light, normal, strong. grip: what the help thinks the car can hold in the corner ahead; full gas
 * and full steering hold about 25 m/s2 in corners of 50 to 100 m, a drift 35 and more. wide: pull to the side that starts
 * the help in the corner. start, end: need of a corner ahead that starts and ends the help, full: brake all the way down,
 * least: weakest brake; turn, turned: steering where the brake for the corner ahead begins to give way to only lifting the
 * gas, and where nothing of it is left. ahead: seconds for ss_brake_wide(). inside: the brake in the corner itself. Tried
 * there on the phone: the full brake (the car goes straight on), only the gas away, a short full tap; this one hit least. */
enum { SS_GRIP, SS_WIDE = 3, SS_START = 6, SS_END, SS_FULL, SS_LEAST, SS_TURN, SS_TURNED, SS_AHEAD, SS_INSIDE, SS_NUMBERS };

/* move: the way since the last frame, nose: where the car points, ahead: where the line goes at the car, height: metres above
 * the line, steer: -1 to 1. level: 1 light, 2 normal, 3 strong, 4 release gas. Returns 0 = the gas stays, or 1 + how far the brake goes
 * down (1 = only the gas is taken away). */
static inline float ss_brake_step(ss_brake_state *s, const float number[SS_NUMBERS], const float (*line)[2], int n, float x, float z, float speed,
    const float move[2], const float nose[2], const float ahead[2], float height, float steer, float dt, int level, float corner[2])
{
    float way = hypotf(move[0], move[1]), look = hypotf(nose[0], nose[1]), line_way = hypotf(ahead[0], ahead[1]);
    float need = 0, wide = 0, much = 0;
    /* slides: sideways already, a drift does the slowing; along: the car goes the way of the line */
    int slides = way > .1f && look > .1f && move[0] * nose[0] + move[1] * nose[1] < (s->on ? .85f : .92f) * way * look;
    int along = way > .1f && line_way > .1f && move[0] * ahead[0] + move[1] * ahead[1] > .5f * way * line_way;
    if (corner) corner[0] = corner[1] = 0;
    /* Reject other decks in both directions; keep the tighter jump limit above the road. */
    if (!(level > 0 && level <= 4 && speed > SS_BRAKE_SLOW && height >= -4 && height < 1.5f && !slides && along)) {
        *s = (ss_brake_state){0};
        return 0;
    }
    int strength = level == 4 ? 2 : level;
    float start = level == 4 ? 1 : number[SS_START], end = level == 4 ? .4f : number[SS_END];
    {
        much = number[SS_WIDE + strength - 1] * (level == 4 ? .5f : 1);
        need = ss_brake_need(line, n, x, z, speed, number[SS_GRIP + strength - 1], corner);
        wide = ss_brake_wide(line, n, x, z, speed, move, number[SS_AHEAD]);
    }
    float soft = fminf(dt * 20, 1);                              /* the line is laid anew every few metres and trembles */
    s->need += (need - s->need) * soft;
    s->wide += (wide - s->wide) * soft;
    if (s->need > start || (much > 0 && s->wide > much)) { s->on = 1; s->quiet = 0; }
    else if (s->on && s->need < end && s->wide < much * .8f + (much > 0 ? 0 : 1e9f) && (s->quiet += dt) > .05f) s->on = 0;
    if (!s->on) return 0;
    if (level == 4) return 1;                               /* release only, including while running wide */
    float keep = fmaxf(0, fminf(1, (number[SS_TURNED] - fabsf(steer)) / (number[SS_TURNED] - number[SS_TURN])));
    float before = s->need > number[SS_END] ? fmaxf(number[SS_LEAST], s->need / number[SS_FULL]) * keep : 0;
    return 1 + fminf(1, fmaxf(before, much > 0 && s->wide > much ? number[SS_INSIDE] : 0));
}
