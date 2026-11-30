#define UNICODE
#define WIN32_LEAN_AND_MEAN
#include "stylos/ridiculous-inbetweener/labels.h"

#include <stdint.h>
#include <string.h>
#include <windows.h>

extern BYTE gravity_font[], gravity_font_end[];

static HDC dc;
static HFONT gravity, cjk;
static DWORD* mask;

static HFONT make_font(const WCHAR* family, int weight) {
  return CreateFontW(-16, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                     OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                     DEFAULT_PITCH, family);
}

static BOOL prepare_labels(void) {
  if (dc)
    return TRUE;
  BITMAPINFO info = {0};
  info.bmiHeader = (BITMAPINFOHEADER){.biSize = sizeof(info.bmiHeader),
                                      .biWidth = LabelWidth,
                                      .biHeight = -LabelHeight,
                                      .biPlanes = 1,
                                      .biBitCount = 32,
                                      .biCompression = BI_RGB};
  void* bits = NULL;
  HDC scratch = CreateCompatibleDC(NULL);
  HBITMAP surface =
      CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0);
  if (!scratch || !surface || !bits || !SelectObject(scratch, surface)) {
    if (scratch)
      DeleteDC(scratch);
    if (surface)
      DeleteObject(surface);
    return FALSE;
  }
  DWORD count = 0;
  DWORD size = (DWORD)((uintptr_t)gravity_font_end - (uintptr_t)gravity_font);
  if (AddFontMemResourceEx(gravity_font, size, NULL, &count))
    gravity = make_font(L"GravityBold8", FW_NORMAL);
  cjk = make_font(L"Microsoft YaHei", FW_BOLD);
  SetTextColor(scratch, RGB(255, 255, 255));
  SetBkMode(scratch, TRANSPARENT);
  mask = bits;
  dc = scratch;
  return TRUE;
}

static BOOL numeral(WCHAR code, int x) {
  // Match the hard pixel edges of GravityBold8 for these common ideographs.
  const WCHAR digits[] = L"一二三四";
  static const WORD rows[][12] = {
      {0, 0, 0, 0, 0, 0xfff, 0xfff, 0, 0, 0, 0, 0},
      {0, 0, 0x3fc, 0x3fc, 0, 0, 0, 0, 0, 0xfff, 0xfff, 0},
      {0, 0x7fe, 0x7fe, 0, 0, 0x3fc, 0x3fc, 0, 0, 0xfff, 0xfff, 0},
      {0, 0xfff, 0xfff, 0xc33, 0xcb3, 0xcbb, 0xe7b, 0xc03, 0xc03, 0xfff, 0xfff,
       0}};
  unsigned i = 0;
  while (digits[i] && digits[i] != code)
    ++i;
  if (!digits[i])
    return FALSE;
  for (int y = 0; y < 12; ++y) {
    for (int column = 0; column < 12 && x + column < LabelWidth; ++column)
      if (rows[i][y] & (1u << column))
        mask[(y + 3) * LabelWidth + x + column] = 0xffffff;
  }
  return TRUE;
}

BOOL make_label(KeyLabel* label, const WCHAR* text) {
  memset(label, 0, sizeof(*label));
  if (!prepare_labels())
    return FALSE;
  GdiFlush();
  memset(mask, 0, LabelWidth * LabelHeight * sizeof(*mask));

  int x = 0;
  for (unsigned i = 0; text[i] && x < LabelWidth; ++i) {
    WCHAR code = text[i];
    if (numeral(code, x)) {
      x += 15;
      continue;
    }
    int chars =
        IS_HIGH_SURROGATE(code) && IS_LOW_SURROGATE(text[i + 1]) ? 2 : 1;
    HFONT font = code < 0x100 && gravity ? gravity : cjk;
    if (!font)
      font = GetStockObject(DEFAULT_GUI_FONT);
    SelectObject(dc, font);
    SIZE size = {0};
    GetTextExtentPoint32W(dc, text + i, chars, &size);
    TextOutW(dc, x, 1, text + i, chars);
    x += size.cx > 1 ? size.cx : 1;
    i += chars - 1;
  }
  GdiFlush();

  int left = LabelWidth, top = LabelHeight, right = 0, bottom = 0;
  int limit = x < LabelWidth ? x : LabelWidth;
  for (int y = 0; y < LabelHeight; ++y) {
    for (int column = 0; column < limit; ++column) {
      if (!(mask[y * LabelWidth + column] & 0xff))
        continue;
      if (column < left)
        left = column;
      if (column >= right)
        right = column + 1;
      if (y < top)
        top = y;
      bottom = y + 1;
    }
  }
  if (right <= left || bottom <= top)
    return FALSE;
  label->width = (unsigned)(right - left);
  label->height = (unsigned)(bottom - top);
  for (int y = top; y < bottom; ++y) {
    for (int column = left; column < right; ++column)
      if (mask[y * LabelWidth + column] & 0xff)
        label->rows[y - top][(column - left) / 8] |=
            (BYTE)(1u << ((column - left) % 8));
  }
  return TRUE;
}
