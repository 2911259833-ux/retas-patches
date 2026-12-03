#pragma once

#include <math.h>

typedef struct {
  double x, y;
} FillPoint;

typedef void (*FillVisit)(void* context, double t);

// Clip the packet segment to editable pixels before walking the grid. Sample
// inside each crossed cell, including thin diagonal slivers. A corner touched
// at a single instant does not seed either of its two off-path neighbours.
static int clip_axis(double start, double delta, int extent, double* enter,
                     double* leave) {
  if (delta == 0)
    return start >= 0 && start < extent;
  double a = -start / delta, b = (extent - start) / delta;
  *enter = fmax(*enter, fmin(a, b));
  *leave = fmin(*leave, fmax(a, b));
  return *enter < *leave;
}

static double first_edge(double start, double delta, double t, int extent) {
  double value = fmin(extent, fmax(0, start + t * delta));
  return delta > 0 ? floor(value) + 1 : ceil(value) - 1;
}

static void visit_segment(FillPoint a, FillPoint b, int width, int height,
                          FillVisit visit, void* context) {
  double dx = b.x - a.x, dy = b.y - a.y, enter = 0, leave = 1;
  if (!isfinite(dx) || !isfinite(dy))
    return;
  if (clip_axis(a.x, dx, width, &enter, &leave) &&
      clip_axis(a.y, dy, height, &enter, &leave)) {
    double edge_x = first_edge(a.x, dx, enter, width);
    double edge_y = first_edge(a.y, dy, enter, height);
    while (enter < leave) {
      double x =
          dx && edge_x > 0 && edge_x < width ? (edge_x - a.x) / dx : INFINITY;
      double y =
          dy && edge_y > 0 && edge_y < height ? (edge_y - a.y) / dy : INFINITY;
      double end = fmin(leave, fmin(x, y));
      if (end > enter)
        visit(context, (enter + end) * 0.5);
      if (end >= leave)
        break;
      if (x <= end)
        edge_x += copysign(1.0, dx);
      if (y <= end)
        edge_y += copysign(1.0, dy);
      enter = fmax(enter, end);
    }
  }
  if (b.x >= 0 && b.x < width && b.y >= 0 && b.y < height)
    visit(context, 1);
}
