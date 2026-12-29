#ifndef SS_MODES_TUNING_H
#define SS_MODES_TUNING_H

/* Own interpretation: the readable pickup transforms specify no collision
 * bounds. Keep the sphere and presentation distances together for tuning.
 * Sweeping short movements prevents a low simulation rate skipping a pickup;
 * long movements are respots and must not collect through intervening walls. */
static const struct {
    float pickup_radius, pickup_visibility, pickup_height;
    float drift_match_radius, pickup_segment_max;
    unsigned wave_finish_ticks;
    float impact_min_distance, impact_max_distance;
    unsigned announcement_priority, impact_priority;
} ss_modes_tuning = {3.5f, 130.0f, 1.4f, 5.0f, 20.0f, 2, 2.0f, 125.0f, 0, 64};

#endif
