#pragma once
#include <math.h>
#include <stdbool.h>

typedef struct {
  double x, y;
} CirclePoint;

typedef struct {
  CirclePoint center;
  double radius;
} Circle;

static inline double point_distance(CirclePoint a, CirclePoint b) {
  return hypot(a.x - b.x, a.y - b.y);
}

/* Work relative to A to preserve precision far from the canvas origin.
   min_distance is the document-space equivalent of one client pixel. */
static inline bool circle_through(CirclePoint a, CirclePoint b, CirclePoint c,
                                  double min_distance, Circle* circle) {
  const double bx = b.x - a.x, by = b.y - a.y;
  const double cx = c.x - a.x, cy = c.y - a.y;
  const double ab = hypot(bx, by), ac = hypot(cx, cy);
  const double bc = point_distance(b, c);
  const double span = fmax(ab, fmax(ac, bc));
  const double area = bx * cy - by * cx;
  if (fmin(ab, fmin(ac, bc)) < min_distance ||
      fabs(area) < span * fmax(min_distance, span * 0.005))
    return false;

  const double x = (cy * ab * ab - by * ac * ac) / (2 * area);
  const double y = (bx * ac * ac - cx * ab * ab) / (2 * area);
  const double radius = hypot(x, y);
  if (!isfinite(radius) || radius > 100000 || !isfinite(a.x + x) ||
      !isfinite(a.y + y))
    return false;
  *circle = (Circle){{a.x + x, a.y + y}, radius};
  return true;
}
