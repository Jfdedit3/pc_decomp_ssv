/* Ported from back-on-air src/streak_rebuild.h. Copyright (c) 2026 xenophobentx.
 * MIT License, see THIRD_PARTY_NOTICES.md. */
#ifndef STREAK_REBUILD_H
#define STREAK_REBUILD_H
#include <stdint.h>
#include <stdbool.h>
enum { kStreakW = 256, kStreakH = 256, kStreakFrames = 16, kStreakSliceBytes = 32768 };
bool StreakInterleaved(const uint8_t *slices4);
uint32_t StreakHash(const uint8_t *slices4);
void StreakRebuild(const uint8_t *slices4, uint8_t *out16);
#endif
