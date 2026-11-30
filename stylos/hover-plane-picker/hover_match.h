#ifndef STYLOS_HOVER_PLANE_PICKER_HOVER_MATCH_H_
#define STYLOS_HOVER_PLANE_PICKER_HOVER_MATCH_H_
#include <stddef.h>

#include "./plane_selection.h"

enum {
  TraceRadius = 8,
  TraceDiameter = 2 * TraceRadius + 1,
  TraceCapacity = TraceDiameter * TraceDiameter,
  NoTrace = 10000
};

typedef struct {
  int distance[PLANE_COUNT], quality[PLANE_COUNT];
} TraceEvidence;

enum TraceSensitivity { TraceSolid, TraceThin, TraceFaint, TraceSubtle };

static int color_channel(uint32_t color, int channel) {
  return (color >> (channel * 8)) & 255;
}

static int color_distance(uint32_t a, uint32_t b) {
  int r = color_channel(a, 0) - color_channel(b, 0);
  int g = color_channel(a, 1) - color_channel(b, 1);
  int blue = color_channel(a, 2) - color_channel(b, 2);
  return r * r + g * g + blue * blue;
}

static uint32_t midpoint_color(uint32_t a, uint32_t b) {
  uint32_t result = 0;
  for (int channel = 0; channel < 3; ++channel) {
    unsigned average =
        (color_channel(a, channel) + color_channel(b, channel)) / 2;
    result |= average << (channel * 8);
  }
  return result;
}

/* Match a pixel to an ink-to-paper blend. The small residual tolerance
   rejects unrelated colors while still allowing faint antialiased lines. */
static int trace_pixel(const uint32_t colors[PLANE_COUNT], unsigned slots,
                       uint32_t paper, uint32_t pixel,
                       enum TraceSensitivity sensitivity, int* error,
                       int* confidence) {
  int delta[3], contrast = 0;
  for (int channel = 0; channel < 3; ++channel) {
    delta[channel] =
        color_channel(pixel, channel) - color_channel(paper, channel);
    contrast += delta[channel] * delta[channel];
  }
  int best = 21 * 21, runner = 21 * 21, winner = -1;
  int thin = sensitivity != TraceSolid;
  static const int contrast_floor[] = {16, 8, 5, 3};
  static const int opacity_floor[] = {24, 8, 3, 1};
  int min_contrast = contrast_floor[sensitivity];
  int min_opacity = opacity_floor[sensitivity];
  if (contrast < min_contrast * min_contrast)
    return -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot) {
    if (!(slots & (1u << slot)))
      continue;
    int ink[3], norm = 0, dot = 0;
    for (int channel = 0; channel < 3; ++channel) {
      ink[channel] =
          color_channel(colors[slot], channel) - color_channel(paper, channel);
      norm += ink[channel] * ink[channel];
      dot += ink[channel] * delta[channel];
    }
    if (!norm || dot <= 0)
      continue;
    int opacity = dot < norm ? dot * 256 / norm : 256;
    if (opacity < min_opacity)
      continue;
    int distance = 0;
    for (int channel = 0; channel < 3; ++channel) {
      int residual = delta[channel] - ink[channel] * opacity / 256;
      distance += residual * residual;
    }
    if (thin && 4 * distance > contrast)
      continue;
    int score = thin ? 256 * distance / contrast + (256 - opacity) / 12
                     : distance + (256 - opacity) / 3;
    if (score < best) {
      if (winner >= 0 && colors[slot] != colors[winner])
        runner = best;
      best = score;
      winner = slot;
    } else if (winner >= 0 && colors[slot] != colors[winner] &&
               score < runner) {
      runner = score;
    }
  }
  *error = best;
  if (confidence)
    *confidence = runner - best;
  return winner;
}

static int match_rendered_trace(const uint32_t colors[PLANE_COUNT],
                                unsigned slots, uint32_t paper,
                                const Sample* samples, int count) {
  unsigned char labels[TraceDiameter][TraceDiameter] = {{0}};
  uint16_t errors[TraceDiameter][TraceDiameter];
  for (int i = 0; i < count; ++i) {
    int x = samples[i].dx + TraceRadius, y = samples[i].dy + TraceRadius;
    if (samples[i].color == UINT32_MAX || (unsigned)x >= TraceDiameter ||
        (unsigned)y >= TraceDiameter)
      continue;
    int error;
    int slot = trace_pixel(colors, slots, paper, samples[i].color, TraceSolid,
                           &error, NULL);
    if (slot < 0)
      continue;
    labels[y][x] = slot + 1;
    errors[y][x] = error;
  }

  int nearest[PLANE_COUNT], support[PLANE_COUNT] = {0};
  for (int i = 0; i < PLANE_COUNT; ++i)
    nearest[i] = 10000;
  for (int y = 0; y < TraceDiameter; ++y) {
    for (int x = 0; x < TraceDiameter; ++x) {
      int label = labels[y][x];
      if (!label)
        continue;
      int adjacent =
          (x > 0 && labels[y][x - 1] == label) ||
          (y > 0 && labels[y - 1][x] == label) ||
          (x > 0 && y > 0 && labels[y - 1][x - 1] == label) ||
          (x + 1 < TraceDiameter && y > 0 && labels[y - 1][x + 1] == label) ||
          (x + 1 < TraceDiameter && labels[y][x + 1] == label) ||
          (y + 1 < TraceDiameter && labels[y + 1][x] == label) ||
          (x > 0 && y + 1 < TraceDiameter && labels[y + 1][x - 1] == label) ||
          (x + 1 < TraceDiameter && y + 1 < TraceDiameter &&
           labels[y + 1][x + 1] == label);
      if (!adjacent)
        continue;
      int dx = x - TraceRadius, dy = y - TraceRadius;
      int distance = dx * dx + dy * dy;
      int score = errors[y][x] + 15 * distance;
      int slot = label - 1;
      if (distance <= 9 && score < nearest[slot])
        nearest[slot] = score;
      ++support[slot];
    }
  }
  int best = 10000, winner = -1;
  for (int i = 0; i < PLANE_COUNT; ++i) {
    if (nearest[i] == 10000 || support[i] < 2)
      continue;
    int bonus = support[i] < 12 ? support[i] : 12;
    int score = nearest[i] - 14 * bonus;
    if (score < best) {
      best = score;
      winner = i;
    }
  }
  return winner;
}

/* An exact center hit plus a touching pixel of the same ink takes
   precedence at crossings, including thick strokes with no visible backing. */
static int tip_ink(const uint32_t colors[PLANE_COUNT], unsigned slots,
                   uint32_t paper, const Sample* samples, int count) {
  uint32_t center = UINT32_MAX;
  for (int i = 0; i < count; ++i)
    if (!samples[i].dx && !samples[i].dy) {
      center = samples[i].color;
      break;
    }
  if (center == UINT32_MAX || center == 0xffffffUL)
    return -1;
  int expected = -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    if ((slots & (1u << slot)) && colors[slot] == center) {
      expected = slot;
      break;
    }
  if (expected < 0)
    return -1;
  for (int i = 0; i < count; ++i) {
    int x = samples[i].dx, y = samples[i].dy;
    if ((!x && !y) || x * x + y * y > 2 || samples[i].color == UINT32_MAX)
      continue;
    if (samples[i].color == center)
      return expected;
    int error, confidence = 0;
    int slot = trace_pixel(colors, slots, paper, samples[i].color, TraceThin,
                           &error, &confidence);
    if (slot == expected && confidence >= 9)
      return expected;
  }
  return -1;
}

/* Similar pixels on opposing sides can identify the backing directly under a
   stroke. A boundary between two different fills has no such backing. */
static uint32_t paper_across(const uint32_t pixels[TraceCapacity], int x,
                             int y) {
  static const int axes[][2] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}};
  uint32_t center = pixels[y * TraceDiameter + x], paper = UINT32_MAX;
  int best = 0;
  for (int span = 2; span <= 6; span += 2) {
    for (unsigned axis = 0; axis < sizeof axes / sizeof axes[0]; ++axis) {
      int dx = span * axes[axis][0], dy = span * axes[axis][1];
      if ((unsigned)(x - dx) >= TraceDiameter ||
          (unsigned)(x + dx) >= TraceDiameter ||
          (unsigned)(y - dy) >= TraceDiameter ||
          (unsigned)(y + dy) >= TraceDiameter)
        continue;
      uint32_t a = pixels[(y - dy) * TraceDiameter + x - dx];
      uint32_t b = pixels[(y + dy) * TraceDiameter + x + dx];
      if (a == UINT32_MAX || b == UINT32_MAX)
        continue;
      int disagreement = color_distance(a, b);
      if (disagreement > 12 * 12)
        continue;
      int left = color_distance(center, a), right = color_distance(center, b);
      int score = (left < right ? left : right) - 3 * disagreement;
      if (score <= best)
        continue;
      best = score;
      paper = a == b ? a : midpoint_color(a, b);
    }
  }
  return paper;
}

/* Trace ink can fade between pixels. Join nearby same-color samples across
   one-pixel gaps and retain the closest credible segment of each color. */
static int trace_segments(const uint32_t colors[PLANE_COUNT], unsigned slots,
                          uint32_t paper, const Sample* samples, int count,
                          int varied, TraceEvidence* evidence) {
  unsigned char label[TraceCapacity] = {0};
  unsigned char reliable[TraceCapacity];
  uint16_t errors[TraceCapacity], queue[TraceCapacity];
  for (int i = 0; i < PLANE_COUNT; ++i)
    evidence->distance[i] = evidence->quality[i] = NoTrace;
  uint32_t pixels[TraceCapacity];
  if (varied) {
    for (int i = 0; i < TraceCapacity; ++i)
      pixels[i] = UINT32_MAX;
    for (int i = 0; i < count; ++i) {
      int x = samples[i].dx + TraceRadius, y = samples[i].dy + TraceRadius;
      if ((unsigned)x < TraceDiameter && (unsigned)y < TraceDiameter)
        pixels[y * TraceDiameter + x] = samples[i].color;
    }
  }
  for (int i = 0; i < count; ++i) {
    int x = samples[i].dx + TraceRadius, y = samples[i].dy + TraceRadius;
    if (samples[i].color == UINT32_MAX || (unsigned)x >= TraceDiameter ||
        (unsigned)y >= TraceDiameter)
      continue;
    uint32_t backing = varied ? paper_across(pixels, x, y) : paper;
    if (backing == UINT32_MAX || backing == samples[i].color)
      continue;
    int error, confidence;
    int slot = trace_pixel(colors, slots, backing, samples[i].color, TraceThin,
                           &error, &confidence);
    int faint = slot < 0;
    if (faint)
      slot = trace_pixel(colors, slots, backing, samples[i].color, TraceFaint,
                         &error, &confidence);
    if (slot < 0)
      continue;
    int index = y * TraceDiameter + x;
    /* Keep faint pixels from joining stronger segments across a gap. */
    label[index] = slot + 1 + (faint ? PLANE_COUNT : 0);
    reliable[index] = confidence >= 9;
    errors[index] = error;
  }

  static const int neighbors[][2] = {{-2, 0}, {-1, -1}, {-1, 0}, {-1, 1},
                                     {0, -2}, {0, -1},  {0, 1},  {0, 2},
                                     {1, -1}, {1, 0},   {1, 1},  {2, 0}};
  int faint_scores[PLANE_COUNT];
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    faint_scores[slot] = NoTrace;
  for (int start = 0; start < TraceCapacity; ++start) {
    int slot = label[start];
    if (!slot)
      continue;
    int faint = slot > PLANE_COUNT;
    label[start] = 0;
    queue[0] = start;
    int length = 1, distance = NoTrace, sum = 0, clear = 0;
    int left = TraceDiameter, right = 0, top = TraceDiameter, bottom = 0;
    for (int head = 0; head < length; ++head) {
      int index = queue[head], x = index % TraceDiameter,
          y = index / TraceDiameter;
      if (x < left)
        left = x;
      if (x > right)
        right = x;
      if (y < top)
        top = y;
      if (y > bottom)
        bottom = y;
      int dx = x - TraceRadius, dy = y - TraceRadius;
      int radius = dx * dx + dy * dy;
      if (reliable[index]) {
        if (radius < distance)
          distance = radius;
        sum += errors[index];
        ++clear;
      }
      for (unsigned i = 0; i < sizeof neighbors / sizeof neighbors[0]; ++i) {
        int nx = x + neighbors[i][0], ny = y + neighbors[i][1];
        if ((unsigned)nx >= TraceDiameter || (unsigned)ny >= TraceDiameter)
          continue;
        int neighbor = ny * TraceDiameter + nx;
        if (label[neighbor] != slot)
          continue;
        label[neighbor] = 0;
        queue[length++] = neighbor;
      }
    }
    int width = right - left + 1, height = bottom - top + 1;
    if (clear < 2 || distance > 25 ||
        (width >= 4 && height >= 4 && length * 2 > width * height))
      continue;
    /* Below the usual pixel threshold, require three agreeing samples
       near the tip before treating the color as stroke evidence. */
    if (faint && (clear < 3 || (distance > 1 && (distance > 9 || clear < 5))))
      continue;
    if (width < 5 && height < 5) {
      /* A short mark needs a clear hit at the tip. Two pixels must
         touch and have strong color evidence to qualify on their own. */
      if (distance > 1 || (clear == 2 && (width > 2 || height > 2 || sum > 32)))
        continue;
    }
    /* Color evidence confirms each segment. A farther segment cannot win
       solely because it has more pixels or more saturated ink. */
    int quality = sum / clear - (clear < 8 ? clear : 8);
    int index = slot - 1 - (faint ? PLANE_COUNT : 0);
    if (faint && distance > 1) {
      /* A longer faint line can corroborate a slightly off-tip hit.
         Keep it separate so it cannot replace an ordinary hit. */
      int score = 32 * distance + quality;
      if (score < faint_scores[index])
        faint_scores[index] = score;
      continue;
    }
    if (faint) {
      /* Favor clearer segments when the tip distances nearly tie. */
      ++distance;
      quality += 14;
    }
    if (distance < evidence->distance[index] ||
        (distance == evidence->distance[index] &&
         quality < evidence->quality[index])) {
      evidence->distance[index] = distance;
      evidence->quality[index] = quality;
    }
  }
  int faint_slot = -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    if (faint_scores[slot] < NoTrace &&
        (faint_slot < 0 || faint_scores[slot] < faint_scores[faint_slot]))
      faint_slot = slot;
  if (faint_slot < 0)
    return -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot)
    if (colors[slot] != colors[faint_slot] &&
        faint_scores[slot] - faint_scores[faint_slot] < 4)
      return -1;
  return faint_slot;
}

static int choose_trace_segment(const TraceEvidence* evidence) {
  int winner = -1;
  for (int slot = 0; slot < PLANE_COUNT; ++slot) {
    int distance = evidence->distance[slot];
    if (distance == NoTrace)
      continue;
    if (winner < 0 || distance < evidence->distance[winner] ||
        (distance == evidence->distance[winner] &&
         evidence->quality[slot] < evidence->quality[winner]))
      winner = slot;
  }
  return winner;
}
#endif  // STYLOS_HOVER_PLANE_PICKER_HOVER_MATCH_H_
