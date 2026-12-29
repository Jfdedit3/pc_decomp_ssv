/* Host-independent replay of scheduler grants; loaded by test_fps_time.py. */
#include "../android/host/fps_time.h"
int _fltused;

__declspec(dllexport) unsigned take(long long *balance, unsigned mandatory)
{
    return ss_fps_take_credits(balance, mandatory);
}

__declspec(dllexport) float scale(unsigned n, int enabled, int local, int stepping, int replay)
{
    return ss_fps_half_scale(n, enabled, local, stepping, replay);
}

__declspec(dllexport) unsigned whole(float *remainder, float ticks)
{
    return ss_fps_whole(remainder, ticks);
}

__declspec(dllexport) int due(unsigned long long now, unsigned long long previous)
{
    return ss_fps_ai_due(now * 2, previous * 2);
}

__declspec(dllexport) int replay_fast(double rate)
{
    return ss_fps_replay_fast(rate);
}
