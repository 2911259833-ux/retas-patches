#ifndef STYLOS_HOVER_PLANE_PICKER_GESTURE_MATCH_H_
#define STYLOS_HOVER_PLANE_PICKER_GESTURE_MATCH_H_
#include "./hover_match.h"

static int fill_sample(const uint32_t colors[PLANE_COUNT], unsigned slots,
                       uint32_t pixel) {
  int error;
  return trace_pixel(colors, slots, 0xffffffUL, pixel, TraceThin, &error, NULL);
}

static int match_fill_area(const uint32_t colors[PLANE_COUNT], unsigned slots,
                           const Sample* samples, int count, int confirmed) {
  int core[PLANE_COUNT] = {0}, nearest[PLANE_COUNT], center = -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    nearest[slot] = 99;
  for (int i = 0; i < count; ++i) {
    int x = samples[i].dx, y = samples[i].dy, distance = x * x + y * y;
    if (distance > 2 || samples[i].color == UINT32_MAX)
      continue;
    int slot = fill_sample(colors, slots, samples[i].color);
    if (slot < 0)
      continue;
    ++core[slot];
    if (distance < nearest[slot])
      nearest[slot] = distance;
    if (!distance)
      center = slot;
  }
  /* A previously acquired fill may touch the side of the tip as it jitters.
     Only a color acquired on this hold can benefit from edge retention. */
  if (confirmed >= 0 && confirmed < PLANE_COUNT && core[confirmed] >= 2 &&
      nearest[confirmed] <= 1)
    return confirmed;
  if (center >= 0 && core[center] >= 2)
    return center;
  int best = -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    if (nearest[slot] <= 1 && core[slot] >= 5)
      best = slot;
  return best;
}
#endif  // STYLOS_HOVER_PLANE_PICKER_GESTURE_MATCH_H_
