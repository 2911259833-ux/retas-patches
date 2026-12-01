#ifndef STYLOS_HOVER_PLANE_PICKER_PLANE_SELECTION_H_
#define STYLOS_HOVER_PLANE_PICKER_PLANE_SELECTION_H_

#include <stdint.h>

#define PLANE_COUNT 8
typedef struct {
  int candidate, manual_candidate;
  int line, locked_line;
  int hits;
  int keyboard;
  int key_x, key_y;
} Selection;

typedef struct {
  uint32_t color;
  int dx, dy;
} Sample;

static void clear_line(Selection* s) {
  s->line = -1;
  s->hits = 0;
}

static void open_selection(Selection* s, int current) {
  s->candidate = s->manual_candidate = current;
  s->locked_line = -1;
  s->keyboard = 0;
  clear_line(s);
}

static void step_selection(Selection* s, int direction, int x, int y) {
  s->candidate = s->candidate < 0
                     ? (direction > 0 ? 0 : PLANE_COUNT - 1)
                     : (s->candidate + direction + PLANE_COUNT) % PLANE_COUNT;
  s->manual_candidate = s->candidate;
  s->locked_line = -1;
  s->keyboard = 1;
  s->key_x = x;
  s->key_y = y;
  clear_line(s);
}

static int allows_hover(Selection* s, int x, int y) {
  int dx = x - s->key_x, dy = y - s->key_y;
  if (dx < -3 || dx > 3 || dy < -3 || dy > 3)
    s->keyboard = 0;
  return !s->keyboard;
}

static void observe_line(Selection* s, int index) {
  if (index < 0) {
    clear_line(s);
    s->candidate = s->manual_candidate;
    return;
  }
  if (index != s->line) {
    s->candidate = s->manual_candidate;
    s->line = index;
    s->hits = 0;
  }
  if (s->hits < 2)
    ++s->hits;
  if (s->hits == 2)
    s->candidate = index;
}

static inline int trace_display_candidate(const Selection* s) {
  return s->locked_line >= 0 ? s->locked_line : s->manual_candidate;
}

static inline void observe_trace(Selection* s, int index) {
  observe_line(s, index);
  if (s->hits >= 2)
    s->locked_line = s->line;
  s->candidate = trace_display_candidate(s);
}

/* A missing sample between two good readings should not wipe out the
   evidence gathered during a sweep. Each vote comes from a distinct place. */
enum { PathSamples = 9 };
typedef struct {
  int slots[PathSamples], xs[PathSamples], ys[PathSamples], count, next, x, y;
  unsigned int last_move;
} TracePath;

static inline void sweep_direction(const TracePath* path, int x, int y,
                                   unsigned int now, int* dx, int* dy) {
  *dx = *dy = 0;
  if (now - path->last_move > 160)
    return;
  for (int i = 0; i < path->count; ++i) {
    int index = (path->next + PathSamples - 1 - i) % PathSamples;
    int sx = x - path->xs[index], sy = y - path->ys[index];
    if (sx > 24 || sx < -24 || sy > 24 || sy < -24)
      break;
    if (sx * sx + sy * sy >= 16) {
      *dx = sx;
      *dy = sy;
      return;
    }
  }
}

static inline void follow_trace(Selection* s, TracePath* path, int slot,
                                int strong, int x, int y, unsigned int now) {
  int dx = x - path->x, dy = y - path->y;
  if (path->count && (now - path->last_move > 160 || dx > 32 || dx < -32 ||
                      dy > 32 || dy < -32))
    path->count = path->next = 0;
  int moved = !path->count || dx * dx + dy * dy >= 4;
  if (moved) {
    path->slots[path->next] = slot;
    path->xs[path->next] = x;
    path->ys[path->next] = y;
    path->next = (path->next + 1) % PathSamples;
    if (path->count < PathSamples)
      ++path->count;
    path->x = x;
    path->y = y;
    path->last_move = now;
  }
  observe_trace(s, slot);
  if (slot < 0)
    return;
  int votes = 0;
  if (moved) {
    int misses = 0;
    for (int i = 0; i < path->count; ++i) {
      int index = (path->next + PathSamples - 1 - i) % PathSamples;
      if (path->slots[index] == slot) {
        ++votes;
        misses = 0;
      } else if (path->slots[index] >= 0 || ++misses > 2) {
        break;
      }
    }
  }
  if (strong || votes >= 3)
    s->candidate = s->locked_line = slot;
}

#ifndef PLANE_SELECTION_SKIP_LEGACY_MATCH
/* A small distance penalty favors the pixel directly under the tip.
   Large color differences count as no match. Order breaks equal scores. */
static int match_samples(const uint32_t* palette, int count,
                         const Sample* samples, int length) {
  int winner = -1, best = 46 * 46;
  for (int i = 0; i < length; ++i) {
    uint32_t pixel = samples[i].color;
    if (pixel == UINT32_MAX)
      continue;
    for (int j = 0; j < count; ++j) {
      int r_pixel = (pixel >> 0) & 255;
      int r_color = (palette[j] >> 0) & 255;
      int r = r_pixel - r_color;
      int g_pixel = (pixel >> 8) & 255;
      int g_color = (palette[j] >> 8) & 255;
      int g = g_pixel - g_color;
      int b_pixel = (pixel >> 16) & 255;
      int b_color = (palette[j] >> 16) & 255;
      int b = b_pixel - b_color;
      int dx = samples[i].dx, dy = samples[i].dy;
      int score = r * r + g * g + b * b + 40 * (dx * dx + dy * dy);
      if (score < best) {
        best = score;
        winner = j;
      }
    }
  }
  return winner;
}

#endif

#endif  // STYLOS_HOVER_PLANE_PICKER_PLANE_SELECTION_H_
