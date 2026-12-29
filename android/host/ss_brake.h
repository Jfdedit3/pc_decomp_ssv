/* Mix the game's own corner braking into an automatic throttle. The caller
 * supplies speed in m/s, height in metres and the three horizontal headings.
 * Returning zero immediately restores the unmodified player controls. */
#pragma once
#include <math.h>

static inline float ss_brake_step(int level, float brake, float gas, float speed,
    const float move[2], const float nose[2], const float ahead[2], float height)
{
    /* A combined brake and throttle command initiates an AI drift. Never
     * trigger this on the player's behalf, or brake while already sliding. */
    if (!(level >= 1 && level <= 4 && brake > 0 && brake <= 1 && gas == 0 &&
          isfinite(speed) && speed > 26.8f && height >= -4 && height < 1.5f)) return 0;
    float way = hypotf(move[0], move[1]), look = hypotf(nose[0], nose[1]), road = hypotf(ahead[0], ahead[1]);
    if (!(way > .1f && look > .1f && road > .1f &&
          move[0] * nose[0] + move[1] * nose[1] > .92f * way * look &&
          move[0] * ahead[0] + move[1] * ahead[1] > .5f * way * road)) return 0;
    /* 4 lifts only. Normal (2) uses the original pressure exactly. */
    return level == 4 ? 1 : 1 + fminf(1, brake * (.5f * level));
}
