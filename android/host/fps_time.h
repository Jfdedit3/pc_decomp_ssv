/* Method from back-on-air, patch.cpp, commit 02f2ede5ff9f.
 * Copyright (c) 2026 xenophobentx. MIT; see THIRD_PARTY_NOTICES.md.
 * Port changes: exact half-tick arithmetic and a measured replay guard. */
#ifndef SS_FPS_TIME_H
#define SS_FPS_TIME_H

/* Half-tick units are exact for the optional 60 Hz slow-motion updates. */
static inline float ss_fps_half_scale(unsigned credits, int enabled, int local,
                                      int stepping, int replay)
{
    return enabled && local && !stepping && !replay ? credits * 0.5f : 1.0f;
}

static inline unsigned ss_fps_whole(float *remainder, float ticks)
{
    *remainder += ticks;
    unsigned whole = (unsigned)*remainder;
    *remainder -= (float)whole;
    return whole;
}

static inline int ss_fps_replay_fast(double rate)
{
    return rate >= 0.90 && rate <= 1.10;
}

/* Signed ns * 60 credits; preserve the half-tick rounding allowance. */
static inline unsigned ss_fps_take_credits(long long *balance, unsigned mandatory)
{
    unsigned n = *balance > 0 ? (unsigned)(*balance / 1000000000LL) : 0;
    if (n > 4) n = 4;
    if (n < mandatory) n = mandatory;
    *balance -= (long long)n * 1000000000LL;
    if (*balance > 4500000000LL) *balance = 4500000000LL;
    return n;
}

static inline int ss_fps_ai_due(unsigned long long now, unsigned long long previous)
{
    return now - previous >= 4; /* two game ticks, in half-tick units */
}

#endif
