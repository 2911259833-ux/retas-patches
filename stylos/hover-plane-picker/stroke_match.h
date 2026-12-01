#ifndef STYLOS_HOVER_PLANE_PICKER_STROKE_MATCH_H_
#define STYLOS_HOVER_PLANE_PICKER_STROKE_MATCH_H_
#include "./hover_match.h"

/* Follow a short chord through the pen tip. At each position compare the ink
   against the backing on both sides of the stroke. Different fills may meet
   underneath the stroke. A plain fill boundary supplies only one contrast. */
static int chord_pixel(const uint32_t* pixels, int x, int y) {
  if ((unsigned)(x + TraceRadius) >= TraceDiameter ||
      (unsigned)(y + TraceRadius) >= TraceDiameter)
    return -1;
  uint32_t pixel = pixels[(y + TraceRadius) * TraceDiameter + x + TraceRadius];
  if (pixel == UINT32_MAX)
    return -1;
  return pixel;
}

static int stroke_offset(int unit, int distance) {
  int value = unit * distance;
  return value < 0 ? -((-value + 8) / 16) : (value + 8) / 16;
}

static int chord_ink(const uint32_t* pixels, const uint32_t* colors,
                     unsigned slots, int x, int y, int nx, int ny) {
  int ink = chord_pixel(pixels, x, y);
  if (ink < 0)
    return -1;
  for (int span = 3; span <= 5; span += 2) {
    int dx = stroke_offset(nx, span), dy = stroke_offset(ny, span);
    int a = chord_pixel(pixels, x - dx, y - dy),
        b = chord_pixel(pixels, x + dx, y + dy);
    if (a < 0 || b < 0 || color_distance(a, ink) < 15 * 15 ||
        color_distance(b, ink) < 15 * 15)
      continue;
    int error, confidence = 0;
    int slot =
        trace_pixel(colors, slots, a, ink, TraceThin, &error, &confidence);
    if (slot < 0 || confidence < 8 || error > 30)
      continue;
    if (a == b)
      return slot;
    int other =
        trace_pixel(colors, slots, b, ink, TraceThin, &error, &confidence);
    if (other == slot && confidence >= 8 && error <= 30)
      return slot;
  }
  return -1;
}

static int crossing_stroke(const uint32_t* colors, unsigned slots,
                           const Sample* samples, int count, int tip,
                           int move_x, int move_y) {
  static const int axis[][2] = {{16, 0}, {15, 6},  {11, 11},  {6, 15},
                                {0, 16}, {-6, 15}, {-11, 11}, {-15, 6}};
  uint32_t pixels[TraceCapacity];
  for (int i = 0; i < TraceCapacity; ++i)
    pixels[i] = UINT32_MAX;
  for (int i = 0; i < count; ++i) {
    int x = samples[i].dx + TraceRadius, y = samples[i].dy + TraceRadius;
    if ((unsigned)x < TraceDiameter && (unsigned)y < TraceDiameter)
      pixels[y * TraceDiameter + x] = samples[i].color;
  }
  int support[PLANE_COUNT] = {0}, aligned[PLANE_COUNT] = {0};
  for (unsigned i = 0; i < sizeof axis / sizeof axis[0]; ++i) {
    int dx = axis[i][0], dy = axis[i][1];
    for (int offset = -1; offset <= 1; ++offset) {
      int ox = stroke_offset(-dy, offset), oy = stroke_offset(dx, offset);
      int hits[2][PLANE_COUNT] = {{0}};
      for (int side = 0; side <= 1; ++side) {
        int sign = side ? 1 : -1;
        for (int r = 3; r <= 6; ++r) {
          int x = ox + sign * stroke_offset(dx, r);
          int y = oy + sign * stroke_offset(dy, r);
          int slot = chord_ink(pixels, colors, slots, x, y, -dy, dx);
          if (slot >= 0)
            ++hits[side][slot];
        }
      }
      for (int slot = 0; slot < PLANE_COUNT; ++slot)
        if (hits[0][slot] >= 2 && hits[1][slot] >= 2) {
          int score = hits[0][slot] + hits[1][slot];
          if (offset) {
            if (score < 6)
              continue;
            score -= 2;
          }
          if (score > support[slot])
            support[slot] = score;
          int cross = dx * move_y - dy * move_x;
          int along = dx * move_x + dy * move_y;
          if ((move_x || move_y) && 4 * cross * cross <= along * along &&
              score > aligned[slot])
            aligned[slot] = score;
        }
    }
  }
  if (tip >= 0 && support[tip] >= 4)
    return tip;
  int best = -1, runner = 0;
  for (int slot = 0; slot < PLANE_COUNT; ++slot) {
    if (!support[slot])
      continue;
    if (aligned[slot] >= 5)
      support[slot] += 2;
    if (best < 0 || support[slot] > support[best]) {
      if (best >= 0)
        runner = support[best];
      best = slot;
    } else if (support[slot] > runner) {
      runner = support[slot];
    }
  }
  if (best < 0)
    return -1;
  return support[best] >= runner + 2 ? best : -1;
}
#endif  // STYLOS_HOVER_PLANE_PICKER_STROKE_MATCH_H_
