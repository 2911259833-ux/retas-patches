/* Exercise the same position and drag functions as the canvas subclass. */
#include "../../stylos/brush-resize/brush.c"
#undef NDEBUG
#include <assert.h>
static DWORD options;
static DWORD WINAPI test_options(void) {
  return options;
}
int main(void) {
  const RetasModifiers test = {.brush_options = test_options};
  mods = &test;
  g.width = (Width){.metric = TRUE,
                    .value = 0.75,
                    .minimum = 0.01,
                    .maximum = 10,
                    .dpi = 254,
                    .zoom = 2};
  g.area = (RECT){20, 40, 220, 240};
  POINT pen = {100, 100};
  g.value = g.width.value;
  position(pen);
  assert(g.centerX == 107.5 && g.centerY == 100 && g.controlRatio == 1);
  options = BrushLeft | BrushMagnify;
  position(pen);
  assert(g.centerX == 85 && g.controlRatio == 2);
  g.initialDistance = distance(pen);
  g.initialValue = g.value;
  resize_to((POINT){115, 100});
  assert(g.value == 1.5);
  resize_to((POINT){85, 100});
  assert(g.value == .01);
  resize_to((POINT){10000, 100});
  assert(g.value == 10);
  options = BrushCenter;
  position(pen);
  assert(g.centerX == 120 && g.centerY == 140 && g.controlRatio == 1);
  g.initialDistance = distance((POINT){100, 140});
  resize_to((POINT){160, 140});
  assert(g.value == 1.5);
  g.initialDistance = 0;
  g.value = g.initialValue;
  resize_to((POINT){121, 140});
  assert(g.value == .75 && g.initialDistance == 1);
  g.width.metric = FALSE;
  g.width.minimum = 1;
  g.width.maximum = 100;
  resize_to((POINT){120, 140});
  assert(g.value == 1);
  return 0;
}
