#pragma once
static int hostFirstEdge, progressFirstEdge = -1;

static int status_text_width(HWND window, const WCHAR* text) {
  HDC dc = GetDC(window);
  if (!dc)
    return 0;
  HFONT font = (HFONT)SendMessageW(window, WM_GETFONT, 0, 0);
  HGDIOBJ previous = font ? SelectObject(dc, font) : NULL;
  SIZE size = {0};
  GetTextExtentPoint32W(dc, text, (int)wcslen(text), &size);
  if (previous)
    SelectObject(dc, previous);
  ReleaseDC(window, dc);
  return size.cx;
}

// Grow the native first part along with the label, so the next host message
// starts after the progress text. Restore the host's edge when the label hides.
static void fit_progress_pane(HWND bar, int width) {
  int edges[256];
  LRESULT count =
      SendMessageW(bar, SB_GETPARTS, ARRAYSIZE(edges), (LPARAM)edges);
  if (count < 2 || count > ARRAYSIZE(edges) || edges[0] < 0) {
    progressFirstEdge = -1;
    return;
  }
  if (edges[0] != progressFirstEdge)
    hostFirstEdge = edges[0];
  int wanted = hostFirstEdge;
  if (width > hostFirstEdge) {
    RECT client;
    GetClientRect(bar, &client);
    int end = edges[1] < 0 ? client.right : min(edges[1], client.right);
    WCHAR next[256];
    LRESULT info = SendMessageW(bar, SB_GETTEXTLENGTHW, 1, 0);
    int reserve = max(0, (end - hostFirstEdge) / 2);
    if (!(HIWORD(info) & SBT_OWNERDRAW) && LOWORD(info) < ARRAYSIZE(next)) {
      next[0] = 0;
      SendMessageW(bar, SB_GETTEXTW, 1, (LPARAM)next);
      reserve = status_text_width(bar, next) + 8;
      if (SendMessageW(bar, SB_GETICON, 1, 0) > 0)
        reserve += GetSystemMetrics(SM_CXSMICON);
    }
    wanted = max(hostFirstEdge, min(width, end - reserve));
  }
  if (wanted != edges[0]) {
    edges[0] = wanted;
    if (SendMessageW(bar, SB_SETPARTS, count, (LPARAM)edges))
      progressFirstEdge = wanted;
  }
}
