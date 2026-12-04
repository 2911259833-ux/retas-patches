#pragma once
// During raster inference the empty input pane can request a smaller area at
// source resolution. Never manufacture an endpoint by downsampling the page.
static POINT frame_from;
static RECT drag_rect, requested_region;
static void outline(HWND w) {
  if (IsRectEmpty(&drag_rect))
    return;
  HDC dc = GetDC(w);
  if (dc) {
    DrawFocusRect(dc, &drag_rect);
    ReleaseDC(w, dc);
  }
}
static RECT artwork_rect(HWND pane, RECT r) {
  POINT corners[2] = {{r.left, r.top}, {r.right, r.bottom}};
  MapWindowPoints(pane, canvas, corners, 2);
  double low[2] = {0}, high[2] = {0};
  BYTE* view = view_of(canvas);
  for (int i = 0; i < 4; ++i) {
    double client[2] = {corners[i & 1].x, corners[i >> 1].y}, p[2];
    MapStylosPoint(host_base + ClientToArtwork, view, p, client);
    for (int k = 0; k < 2; ++k) {
      if (!i || p[k] < low[k])
        low[k] = p[k];
      if (!i || p[k] > high[k])
        high[k] = p[k];
    }
  }
  RECT box = {(LONG)floor(low[0]), (LONG)floor(low[1]), (LONG)ceil(high[0]),
              (LONG)ceil(high[1])};
  return box;
}
static BOOL region_input(HWND w, HWND child, UINT msg, LPARAM lp) {
  LONG x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
  if (msg == WM_LBUTTONDOWN && !child && state && state->method[0]) {
    framing = TRUE;
    frame_from = (POINT){x, y};
    SetRectEmpty(&drag_rect);
    SetCapture(w);
    return TRUE;
  }
  if (!framing)
    return FALSE;
  if (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE ||
      msg == WM_RBUTTONDOWN) {
    outline(w);
    framing = FALSE;
    if (GetCapture() == w)
      ReleaseCapture();
    return TRUE;
  }
  if (msg != WM_LBUTTONUP && msg != WM_MOUSEMOVE)
    return FALSE;
  outline(w);
  SetRect(&drag_rect, min(frame_from.x, x), min(frame_from.y, y),
          max(frame_from.x, x), max(frame_from.y, y));
  if (msg == WM_MOUSEMOVE) {
    outline(w);
    return TRUE;
  }
  framing = FALSE;
  if (drag_rect.right - drag_rect.left >= 5 &&
      drag_rect.bottom - drag_rect.top >= 5 && valid_context(view_of(canvas))) {
    requested_region = artwork_rect(w, drag_rect);
    PostMessageW(frame, LINE_REGION, (WPARAM)w, 0);
  }
  if (GetCapture() == w)
    ReleaseCapture();
  return TRUE;
}
