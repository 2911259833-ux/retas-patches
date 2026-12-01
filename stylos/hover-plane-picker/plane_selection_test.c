#include "./plane_selection.h"

#include <assert.h>
#include <stdio.h>

#include "./gesture_match.h"
#include "./stroke_match.h"
#include "./trace_rescue.h"

static void test_rendered_trace(void) {
  const uint32_t colors[PLANE_COUNT] = {0xff0000, 0x00ff00, 0x0000ff};
  const Sample thin[] = {{0xffffff, 0, 0}, {0x90ff90, 1, 0}, {0x92ff92, 1, 1}};
  const Sample overlap[] = {{0xff3333, 0, 0},
                            {0xff4444, 0, -1},
                            {0x00ff00, 3, 0},
                            {0x00ff00, 3, 1}};
  const Sample dark_paper[] = {{0x237623, 0, 0}, {0x237623, 0, 1}};
  const Sample blank[] = {{0xffffff, 0, 0}, {UINT32_MAX, -1, 0}};
  const Sample main_line[] = {{0x000000, 0, 0}, {0x000000, 0, 1}};
  assert(match_rendered_trace(colors, 7, 0xffffff, thin, 3) == 1);
  assert(match_rendered_trace(colors, 7, 0xffffff, overlap, 4) == 0);
  assert(match_rendered_trace(colors, 7, 0x232323, dark_paper, 2) == 1);
  assert(match_rendered_trace(colors, 5, 0xffffff, thin, 3) == -1);
  assert(match_rendered_trace(colors, 7, 0xffffff, blank, 2) == -1);
  assert(match_rendered_trace(colors, 7, 0xffffff, main_line, 2) == -1);

  const uint32_t drawing[PLANE_COUNT] = {0xff0000, 0x0000ff, 0xff00ff,
                                         0x000000};
  const Sample red_under_cursor[] = {
      {0xffb0b0, 0, 0},  {0xffb0b0, 1, 0},  {0x9999ff, -1, 0},
      {0x9999ff, -2, 0}, {0x9999ff, -3, 0}, {0x9999ff, 2, 0},
      {0x9999ff, 3, 0},  {0x9999ff, 4, 0},  {0x9999ff, 5, 0}};
  const Sample purple_on_shadow[] = {{0xffc9c9, 0, 0}, {0xd0eccc, 1, 0},
                                     {0xd0eccc, 2, 0}, {0xe875e4, 0, 2},
                                     {0xe875e4, 0, 3}, {0xe875e4, 0, 4}};
  const Sample flat_shadow[] = {{0xd0eccc, 0, 0}, {0xd0eccc, 1, 0}};
  const Sample blue[] = {{0xff0000, 0, 0}, {0xff0000, 1, 1}};
  assert(match_rendered_trace(drawing, 15, 0xffffff, red_under_cursor, 9) == 1);
  assert(match_rendered_trace(drawing, 15, 0xd0eccc, purple_on_shadow, 6) == 2);
  assert(match_rendered_trace(drawing, 15, 0xd0eccc, flat_shadow, 2) == -1);
  assert(match_rendered_trace(drawing, 15, 0xffffff, main_line, 2) == 3);
  assert(match_rendered_trace(drawing, 15, 0xffffff, blue, 2) == 0);
}

static int pick_segment(const uint32_t colors[PLANE_COUNT], unsigned slots,
                        uint32_t paper, const Sample* samples, int count) {
  TraceEvidence evidence;
  trace_segments(colors, slots, paper, samples, count, 0, &evidence);
  return choose_trace_segment(&evidence);
}

static void test_trace_segments(void) {
  const uint32_t colors[PLANE_COUNT] = {0x0000ff, 0xff0000, 0xff00ff};
  const Sample faint_curve[] = {{0xffdddd, 0, 0},  {0xffeeee, 0, 1},
                                {0xf6f6ff, -4, 2}, {0xf5f5ff, -2, 2},
                                {0xf4f4ff, -1, 1}, {0xf2f2ff, 1, 1},
                                {0xf7f7ff, 2, 0},  {0xf4f4ff, 3, -1}};
  const Sample strong_curve[] = {{0x0000ff, -3, 2}, {0x0000ff, -2, 2},
                                 {0x0000ff, -1, 1}, {0x0000ff, 0, 0},
                                 {0x0000ff, 1, 0},  {0x0000ff, 2, -1}};
  const Sample short_line[] = {{0xff00ff, 0, 0}, {0xff00ff, 1, 0}};
  const Sample pale_fill[] = {
      {0xf5f5ff, 0, 0}, {0xf5f5ff, 1, 0}, {0xf5f5ff, 2, 0}, {0xf5f5ff, 3, 0},
      {0xf5f5ff, 4, 0}, {0xf5f5ff, 0, 1}, {0xf5f5ff, 1, 1}, {0xf5f5ff, 2, 1},
      {0xf5f5ff, 3, 1}, {0xf5f5ff, 4, 1}, {0xf5f5ff, 0, 2}, {0xf5f5ff, 1, 2},
      {0xf5f5ff, 2, 2}, {0xf5f5ff, 3, 2}, {0xf5f5ff, 4, 2}, {0xf5f5ff, 0, 3},
      {0xf5f5ff, 1, 3}, {0xf5f5ff, 2, 3}, {0xf5f5ff, 3, 3}, {0xf5f5ff, 4, 3}};
  assert(pick_segment(colors, 7, 0xffffff, faint_curve, 8) == 0);
  assert(pick_segment(colors, 7, 0xffffff, strong_curve, 6) == 0);
  assert(pick_segment(colors, 7, 0xffffff, short_line, 2) == 2);
  assert(match_rendered_trace(colors, 7, 0xffffff, short_line, 2) == 2);
  assert(pick_segment(colors, 7, 0xffffff, pale_fill, 20) == -1);

  /* A longer, saturated purple line must not steal the hit from faint blue. */
  const Sample dense[] = {
      {0xffeeee, -2, 0}, {0xffeeee, -1, 0}, {0xffeeee, 0, 0},
      {0xffeeee, 1, 0},  {0xffeeee, 2, 0},  {0xff00ff, -7, 1},
      {0xff00ff, -6, 1}, {0xff00ff, -5, 1}, {0xff00ff, -4, 1},
      {0xff00ff, -3, 1}, {0xff00ff, -2, 1}, {0xff00ff, -1, 1},
      {0xff00ff, 0, 1},  {0xff00ff, 1, 1},  {0xff00ff, 2, 1},
      {0xff00ff, 3, 1},  {0xff00ff, 4, 1},  {0xff00ff, 5, 1},
      {0xff00ff, 6, 1},  {0xff00ff, 7, 1}};
  assert(pick_segment(colors, 7, 0xffffff, dense, 20) == 1);
  assert(pick_segment(colors, 7, 0xffffff, dense + 2, 18) == 1);
  const Sample intersection[] = {
      {0xffadad, -2, 0}, {0xffbaba, -1, 0}, {0xff4ab4, 0, 0},
      {0xffbaba, 1, 0},  {0xffadad, 2, 0},  {0xff00ff, 0, -3},
      {0xff00ff, 0, -2}, {0xff00ff, 0, 2},  {0xff00ff, 0, 3}};
  assert(pick_segment(colors, 7, 0xffffff, intersection, 9) == 1);
  const Sample crossing[] = {
      {0xffadad, -2, 0}, {0xffbaba, -1, 0}, {0xff4ab4, 0, 0},
      {0xffbaba, 1, 0},  {0xffadad, 2, 0},  {0xff00ff, 0, -3},
      {0xff00ff, 0, -2}, {0xff00ff, 0, -1}, {0xff00ff, 0, 1},
      {0xff00ff, 0, 2},  {0xff00ff, 0, 3}};
  TraceEvidence evidence;
  trace_segments(colors, 7, 0xffffff, crossing, 11, 0, &evidence);
  assert(evidence.distance[1] < NoTrace &&
         evidence.distance[1] == evidence.distance[2]);
}

static void test_faint_trace_segments(void) {
  const uint32_t colors[PLANE_COUNT] = {0x0000ff, 0xff0000, 0xff00ff};
  const uint32_t faint_ink[] = {0xfffafa, 0xfffaff};
  for (int i = 0; i < 2; ++i) {
    Sample strokes[] = {{faint_ink[i], -2, 0}, {faint_ink[i], 0, 0},
                        {faint_ink[i], 2, 0},  {0x0000ff, -2, 2},
                        {0x0000ff, -1, 2},     {0x0000ff, 0, 2},
                        {0x0000ff, 1, 2},      {0x0000ff, 2, 2}};
    assert(pick_segment(colors, 7, 0xffffff, strokes, 8) == i + 1);
    assert(pick_segment(colors, 7, 0xffffff, strokes + 1, 7) == 0);
    const Sample centered_noise[] = {{0x0000ff, 0, 0},
                                     {faint_ink[i], -2, 1},
                                     {faint_ink[i], 0, 1},
                                     {faint_ink[i], 2, 1}};
    assert(pick_segment(colors, 7, 0xffffff, centered_noise, 4) == i + 1);
  }
}

static void test_light_table_backing(void) {
  const uint32_t colors[PLANE_COUNT] = {0x000000, 0x0000ff, 0xff0000};
  const uint32_t ink[] = {0x4e6680, 0x5670ff, 0xce6680};
  Sample samples[TraceCapacity];
  int count = 0;
  for (int y = -TraceRadius; y <= TraceRadius; ++y)
    for (int x = -TraceRadius; x <= TraceRadius; ++x)
      if (x * x + y * y <= TraceRadius * TraceRadius)
        samples[count++] = (Sample){y >= 4 ? 0xd0ffcf : 0x9dccff, x, y};
  TraceEvidence evidence;
  trace_segments(colors, 7, 0xd0ffcf, samples, count, 1, &evidence);
  assert(choose_trace_segment(&evidence) == -1);
  for (int slot = 0; slot < 3; ++slot) {
    for (int i = 0; i < count; ++i) {
      int x = samples[i].dx, y = samples[i].dy;
      if (!y)
        samples[i].color = ink[slot];
      if (y == -2 && x >= -2)
        samples[i].color = ink[0];
    }
    trace_segments(colors, 7, 0xd0ffcf, samples, count, 1, &evidence);
    assert(choose_trace_segment(&evidence) == slot);
  }
}

static void test_fill_area(void) {
  const uint32_t colors[PLANE_COUNT] = {0xff0000, 0x00aa00, 0x0000ff, 0xff00ff};
  Sample region[9];
  for (int i = 0; i < 9; ++i)
    region[i] = (Sample){0xff9898, i % 3 - 1, i / 3 - 1};
  region[0].color = 0xffffff;
  region[8].color = 0xff99ff;
  assert(match_fill_area(colors, 15, region, 9, -1) == 0);
  for (int i = 0; i < 9; ++i)
    region[i].color = 0xffbfbf;
  assert(match_fill_area(colors, 15, region, 9, -1) == 0);
  for (int i = 0; i < 9; ++i)
    region[i].color = 0xffffff;
  assert(match_fill_area(colors, 15, region, 9, -1) == -1);
  for (int i = 0; i < 8; ++i)
    region[i].color = i < 4 ? 0xff9999 : 0xffff99;
  assert(match_fill_area(colors, 15, region, 9, -1) == -1);
}

static void test_small_fill_patch(void) {
  const uint32_t colors[PLANE_COUNT] = {0x00ff00, 0x00ffff};
  const uint32_t faded_green = 0x99ff99;
  const uint32_t faded_yellow[] = {0x99ffff, 0xbfffff};
  Sample samples[TraceCapacity];
  for (int opacity = 0; opacity < 2; ++opacity) {
    int count = 0;
    for (int y = -TraceRadius; y <= TraceRadius; ++y) {
      for (int x = -TraceRadius; x <= TraceRadius; ++x) {
        if (x * x + y * y > TraceRadius * TraceRadius)
          continue;
        int inside = x >= 0 && x <= 1 && y >= 0 && y <= 1;
        Sample sample = {inside ? faded_yellow[opacity] : faded_green, x, y};
        samples[count++] = sample;
      }
    }
    assert(match_fill_area(colors, 3, samples, count, -1) == 1);
    for (int i = 0; i < count; ++i)
      if (samples[i].dx || samples[i].dy)
        samples[i].color = faded_green;
    assert(match_fill_area(colors, 3, samples, count, -1) == 0);
  }
}

static void test_tip_and_periphery(void) {
  const uint32_t colors[PLANE_COUNT] = {0xff00ff, 0x0000ff, 0};
  Sample patch[] = {{0x0000ff, 0, 0}, {0x8888ff, 1, 0}, {0xff00ff, 0, 1},
                    {0xff00ff, 1, 1}, {0xff00ff, 2, 1}, {0xff00ff, 3, 1}};
  assert(tip_ink(colors, 7, 0xffffff, patch, 6) == 1);
  patch[0].color = 0xff00ff;
  assert(tip_ink(colors, 7, 0xffffff, patch, 6) == 0);
  const Sample outskirts[] = {{0xffffff, 0, 0},
                              {0xff00ff, 6, 1},
                              {0xff00ff, 7, 1}};
  assert(match_rendered_trace(colors, 7, 0xffffff, outskirts, 3) < 0);
  const Sample crossing[] = {{0, 0, 0},
                             {0, -1, 1},
                             {0, 1, -1},
                             {0xff00ff, 0, 1}};
  assert(tip_ink(colors, 7, 0, crossing, 4) == 2);
}

static void test_highlight_jitter(void) {
  const uint32_t colors[PLANE_COUNT] = {0x00ffff, 0xc0ff80};
  Sample patch[9];
  for (int i = 0; i < 9; ++i)
    patch[i] = (Sample){0xe0ffc0, i % 3 - 1, i / 3 - 1};
  patch[0].color = patch[3].color = patch[6].color = 0x81ffff;
  assert(match_fill_area(colors, 3, patch, 9, -1) == 1);
  assert(match_fill_area(colors, 3, patch, 9, 0) == 0);
  patch[0].color = patch[3].color = patch[6].color = 0xe0ffc0;
  assert(match_fill_area(colors, 3, patch, 9, 0) == 1);
}

static void test_faint_offset_and_rescue(void) {
  const uint32_t colors[PLANE_COUNT] = {0, 0x0000ff, 0xff00ff};
  TraceEvidence evidence;
  for (int offset = 2; offset <= 4; ++offset) {
    Sample stroke[15];
    for (int i = 0; i < 15; ++i)
      stroke[i] = (Sample){0xfffaff, i - 7, offset};
    int faint = trace_segments(colors, 7, 0xffffff, stroke, 15, 0, &evidence);
    assert(choose_trace_segment(&evidence) == -1);
    assert(faint == (offset <= 3 ? 2 : -1));
  }

  Sample circle[RescueCapacity];
  int count = 0;
  for (int y = -RescueRadius; y <= RescueRadius; ++y) {
    for (int x = -RescueRadius; x <= RescueRadius; ++x) {
      if (x * x + y * y > RescueRadius * RescueRadius)
        continue;
      uint32_t ink = y == 2 && x % 3 == 0 ? 0xfcfbff : 0xfcffff;
      circle[count++] = (Sample){ink, x, y};
    }
  }
  assert(match_trace_rescue(colors, 7, circle, count) == 2);
  for (int i = 0; i < count; ++i)
    circle[i].color =
        circle[i].dx == 0 && circle[i].dy == 2 ? 0xfcfbff : 0xfcffff;
  assert(match_trace_rescue(colors, 7, circle, count) == -1);
  for (int i = 0; i < count; ++i)
    circle[i].color = circle[i].dy >= 2 ? 0xfcfbff : 0xfcffff;
  assert(match_trace_rescue(colors, 7, circle, count) == -1);

  Sample crossing[TraceCapacity];
  count = 0;
  for (int y = -TraceRadius; y <= TraceRadius; ++y) {
    for (int x = -TraceRadius; x <= TraceRadius; ++x) {
      if (x * x + y * y > TraceRadius * TraceRadius)
        continue;
      uint32_t ink = 0xffffff;
      if (x >= -1 && x <= 1)
        ink = 0;
      else if (y >= -1 && y <= 1)
        ink = 0;
      else if (y == 3)
        ink = 0xfffaff;
      crossing[count++] = (Sample){ink, x, y};
    }
  }
  trace_segments(colors, 7, 0xffffff, crossing, count, 0, &evidence);
  assert(choose_trace_segment(&evidence) == 0);
}

static void test_trace_lock(void) {
  Selection s = {0};
  open_selection(&s, 1);
  observe_trace(&s, -1);
  assert(s.candidate == 1 && s.locked_line < 0);
  observe_trace(&s, 2);
  assert(s.candidate == 1 && s.locked_line < 0);
  observe_trace(&s, 2);
  assert(s.candidate == 2 && s.locked_line == 2);
  observe_trace(&s, -1);
  observe_trace(&s, 3);
  assert(s.candidate == 2 && s.locked_line == 2);
  observe_trace(&s, 3);
  assert(s.candidate == 3 && s.locked_line == 3);
  open_selection(&s, 3);
  assert(s.candidate == 3 && s.locked_line < 0);
}

static void test_pen_overlay_and_sweep(void) {
  const uint32_t colors[PLANE_COUNT] = {0xff00ff, 0x4b8c00, 0};
  Sample samples[TraceCapacity];
  int n = 0;
  for (int y = -TraceRadius; y <= TraceRadius; ++y) {
    for (int x = -TraceRadius; x <= TraceRadius; ++x) {
      if (x * x + y * y > TraceRadius * TraceRadius)
        continue;
      int side = 2 * y - x;
      uint32_t pixel = side > 0 ? 0xbdeabc : 0xd6ffa7;
      if (side >= -3 && side <= 3)
        pixel = colors[1];
      if (x * x + y * y <= 4)
        pixel = colors[0];
      samples[n++] = (Sample){pixel, x, y};
    }
  }
  assert(crossing_stroke(colors, 7, samples, n, 0, 6, 3) == 1);
  for (int i = 0; i < n; ++i)
    samples[i].color = samples[i].dy < 0 ? 0xbdeabc : 0xd6ffa7;
  assert(crossing_stroke(colors, 7, samples, n, -1, 6, 3) < 0);

  TracePath path = {0};
  Selection s;
  open_selection(&s, 0);
  for (int i = 0; i < 5; ++i)
    follow_trace(&s, &path, i % 2 ? -1 : 1, 0, 3 * i, i, 100 + 16 * i);
  assert(s.locked_line == 1);
  int dx, dy;
  sweep_direction(&path, 18, 6, 196, &dx, &dy);
  assert(dx > 0 && dy > 0);
  follow_trace(&s, &path, 0, 0, 200, 12, 420);
  assert(s.locked_line == 1 && path.count == 1);
  follow_trace(&s, &path, 0, 1, 201, 12, 436);
  assert(s.locked_line == 0);
  open_selection(&s, 0);
  path = (TracePath){0};
  for (int i = 0; i < 7; ++i)
    follow_trace(&s, &path, i % 3 == 0 ? 1 : -1, 0, 3 * i, i, 500 + 16 * i);
  assert(s.locked_line == 1 && path.count == 7);
  open_selection(&s, 0);
  path = (TracePath){0};
  for (int i = 0; i < 11; ++i)
    follow_trace(&s, &path, i % 2, 0, 3 * i, i, 900 + 16 * i);
  assert(s.locked_line < 0 && path.count == PathSamples);
}

int main(void) {
  test_rendered_trace();
  test_tip_and_periphery();
  test_pen_overlay_and_sweep();
  test_highlight_jitter();
  test_trace_segments();
  test_faint_trace_segments();
  test_light_table_backing();
  test_fill_area();
  test_small_fill_patch();
  test_faint_offset_and_rescue();
  test_trace_lock();
  const uint32_t palette[] = {0x382ed0, 0x479121, 0xe05c18};
  const Sample overlap[] = {{0xe05c18, 0, 0}, {0x382ed0, 1, 0}};
  const Sample thin_line[] = {{0xffffff, 0, 0}, {0xe75e24, 1, 1}};
  const Sample blank[] = {{0xffffff, 0, 0}, {UINT32_MAX, -1, 0}};
  assert(match_samples(palette, 3, overlap, 2) == 2);
  assert(match_samples(palette, 3, thin_line, 2) == 2);
  assert(match_samples(palette, 3, blank, 2) == -1);

  Selection s = {0};
  open_selection(&s, 0);
  step_selection(&s, -1, 10, 20);
  assert(s.candidate == 7);
  assert(!allows_hover(&s, 11, 20));
  assert(allows_hover(&s, 14, 20));
  observe_line(&s, 2);
  assert(s.candidate == 7 && s.hits == 1);
  observe_line(&s, 2);
  assert(s.candidate == 2 && s.hits == 2);
  observe_line(&s, -1);
  assert(s.hits == 0 && s.candidate == 7);
  open_selection(&s, -1);
  step_selection(&s, 1, 0, 0);
  assert(s.candidate == 0);
  puts("Plane selection tests passed.");
}
