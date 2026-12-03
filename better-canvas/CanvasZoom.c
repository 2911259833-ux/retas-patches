#include "CanvasView.h"
#include "NavigationTrace.h"
static int nearest_pixel(double value) {
  return (int)(value + (value < 0.0 ? -0.5 : 0.5));
}

void zoom_at(unsigned char* view, POINT pointer, int desired) {
  double client[2] = {pointer.x, pointer.y};
  double artwork[2], before[2], after[2];
  // Project the same artwork point after scaling so rotation and mirroring are
  // included.
  MapStylosPoint(canvas_image + ClientToArtwork, view, artwork, client);
  NAV_TRACE(NavAnchorBefore, nearest_pixel(artwork[0] * 256),
            nearest_pixel(artwork[1] * 256));
  MapStylosPoint(canvas_image + ArtworkToClient, view, before, artwork);
  ApplyStylosZoom(canvas_image + SetZoom, view, (double)desired / ScaleUnits);
  NAV_TRACE(NavZoomDone, desired, 0);
  MapStylosPoint(canvas_image + ArtworkToClient, view, after, artwork);
  int dx = nearest_pixel(after[0] - before[0]);
  int dy = nearest_pixel(after[1] - before[1]);
  if (dx || dy)
    ScrollStylosView(canvas_image + ScrollView, view, dx, dy);
  NAV_TRACE(NavScrollDone, dx, dy);
#ifdef STYLOS_NAV_TRACE
  MapStylosPoint(canvas_image + ClientToArtwork, view, artwork, client);
  NAV_TRACE(NavAnchorAfter, nearest_pixel(artwork[0] * 256),
            nearest_pixel(artwork[1] * 256));
#endif
  int actual = *(int*)(view + ZoomScale);
  DisplayStylosZoom(canvas_image + SetZoomDisplay, view + ZoomControl,
                    actual * (100.0 / ScaleUnits));
}
