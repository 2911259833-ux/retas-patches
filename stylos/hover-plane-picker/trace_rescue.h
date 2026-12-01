#ifndef STYLOS_HOVER_PLANE_PICKER_TRACE_RESCUE_H_
#define STYLOS_HOVER_PLANE_PICKER_TRACE_RESCUE_H_

#include "./hover_match.h"

enum {
  RescueRadius = 10,
  RescueWidth = 2 * RescueRadius + 1,
  RescueCapacity = RescueWidth * RescueWidth
};

static int rescue_index(int x, int y) {
  if ((unsigned)(x + RescueRadius) >= RescueWidth ||
      (unsigned)(y + RescueRadius) >= RescueWidth)
    return -1;
  return (y + RescueRadius) * RescueWidth + x + RescueRadius;
}

static uint32_t rescue_backing(const uint32_t pixels[RescueCapacity],
                               uint32_t ink, int x, int y, int nx, int ny) {
  uint32_t paper = UINT32_MAX;
  int best = 0;
  for (int span = 2; span <= 4; span += 2) {
    int left = rescue_index(x - nx * span, y - ny * span);
    int right = rescue_index(x + nx * span, y + ny * span);
    if (left < 0 || right < 0)
      continue;
    uint32_t a = pixels[left], b = pixels[right];
    if (a == UINT32_MAX || b == UINT32_MAX)
      continue;
    int contrast_a = color_distance(ink, a),
        contrast_b = color_distance(ink, b);
    int variation = color_distance(a, b);
    int support =
        (contrast_a < contrast_b ? contrast_a : contrast_b) - 3 * variation;
    if (support < 9 || support <= best)
      continue;
    best = support;
    paper = a == b ? a : midpoint_color(a, b);
  }
  return paper;
}

static int match_trace_rescue(const uint32_t colors[PLANE_COUNT],
                              unsigned slots, const Sample* samples,
                              int count) {
  uint32_t pixels[RescueCapacity];
  for (int i = 0; i < RescueCapacity; ++i)
    pixels[i] = UINT32_MAX;
  uint32_t first = UINT32_MAX;
  int varied = 0;
  for (int i = 0; i < count; ++i) {
    int index = rescue_index(samples[i].dx, samples[i].dy);
    uint32_t color = samples[i].color;
    if (index < 0 || color == UINT32_MAX)
      continue;
    pixels[index] = color;
    if (first == UINT32_MAX)
      first = color;
    if (color != first)
      varied = 1;
  }
  if (!varied)
    return -1;
  static const int axes[][2] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}};
  int scores[PLANE_COUNT] = {0};
  for (unsigned direction = 0; direction < sizeof axes / sizeof axes[0];
       ++direction) {
    unsigned char labels[RescueCapacity] = {0};
    int dx = axes[direction][0], dy = axes[direction][1];
    for (int i = 0; i < count; ++i) {
      int x = samples[i].dx, y = samples[i].dy;
      uint32_t pixel = samples[i].color;
      int index = rescue_index(x, y);
      if (index < 0 || pixel == UINT32_MAX)
        continue;
      uint32_t paper = rescue_backing(pixels, pixel, x, y, -dy, dx);
      if (paper == UINT32_MAX)
        continue;
      int score, confidence;
      int slot = trace_pixel(colors, slots, paper, pixel, TraceSubtle, &score,
                             &confidence);
      if (slot >= 0 && confidence >= 9)
        labels[index] = (unsigned char)(slot + 1);
    }
    for (int y = -3; y <= 3; ++y) {
      for (int x = -3; x <= 3; ++x) {
        int distance = x * x + y * y;
        if (distance > 9)
          continue;
        int label = labels[rescue_index(x, y)];
        if (!label)
          continue;
        int hits = 1, span = 0;
        for (int side = -1; side <= 1; side += 2) {
          int last = 0;
          for (int step = 1; step <= 6 && step - last <= 3; ++step) {
            int index =
                rescue_index(x + side * dx * step, y + side * dy * step);
            if (index < 0)
              break;
            if (labels[index] != label)
              continue;
            ++hits;
            last = step;
          }
          span += last;
        }
        if (hits < 3 || span < 4)
          continue;
        int score = 100 - 8 * distance + (hits < 6 ? hits : 6);
        if (score > scores[label - 1])
          scores[label - 1] = score;
      }
    }
  }
  int best = -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    if (scores[slot] > 0 && (best < 0 || scores[slot] > scores[best]))
      best = slot;
  if (best < 0)
    return -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    if (slot != best && scores[slot] && colors[slot] != colors[best] &&
        scores[best] - scores[slot] < 4)
      return -1;
  return best;
}

#endif  // STYLOS_HOVER_PLANE_PICKER_TRACE_RESCUE_H_
