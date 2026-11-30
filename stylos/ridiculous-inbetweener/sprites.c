#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
// Win32 extension headers require windows.h first.
// clang-format off
#include <windows.h>
#include <wincodec.h>
// clang-format on
#include "stylos/ridiculous-inbetweener/sprites.h"

#include <stdint.h>

extern BYTE blip_png[], blip_png_end[], boom_png[], boom_png_end[];
extern BYTE newline_png[], newline_png_end[];

static DWORD blips[256 * 32], booms[768 * 256], newlines[320 * 64];
static const struct {
  BYTE *start, *end;
  DWORD* pixels;
  UINT width, height, size, fps, frames;
} sheets[] = {{blip_png, blip_png_end, blips, 256, 32, 32, 24, 8},
              {boom_png, boom_png_end, booms, 768, 256, 128, 24, 7},
              {newline_png, newline_png_end, newlines, 320, 64, 64, 12, 5}};

static void strengthen_alpha(DWORD* pixels, UINT count) {
  for (UINT i = 0; i < count; ++i) {
    DWORD pixel = pixels[i];
    unsigned alpha = pixel >> 24;
    if (!alpha || alpha == 255)
      continue;
    unsigned solid = alpha + alpha * (255u - alpha) / 155u;
    if (solid > 255u)
      solid = 255u;
    pixels[i] = (solid << 24) | (((pixel >> 16 & 255u) * solid / alpha) << 16) |
                (((pixel >> 8 & 255u) * solid / alpha) << 8) |
                ((pixel & 255u) * solid / alpha);
  }
}

static HRESULT decode(IWICImagingFactory* factory, unsigned index) {
  IWICStream* stream = NULL;
  IWICBitmapDecoder* decoder = NULL;
  IWICBitmapFrameDecode* frame = NULL;
  IWICFormatConverter* converter = NULL;
  DWORD length =
      (DWORD)((uintptr_t)sheets[index].end - (uintptr_t)sheets[index].start);
  HRESULT hr = IWICImagingFactory_CreateStream(factory, &stream);
  if (SUCCEEDED(hr))
    hr = IWICStream_InitializeFromMemory(stream, sheets[index].start, length);
  if (SUCCEEDED(hr))
    hr = IWICImagingFactory_CreateDecoderFromStream(
        factory, (IStream*)stream, NULL, WICDecodeMetadataCacheOnLoad,
        &decoder);
  if (SUCCEEDED(hr))
    hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
  if (SUCCEEDED(hr))
    hr = IWICImagingFactory_CreateFormatConverter(factory, &converter);
  if (SUCCEEDED(hr))
    hr = IWICFormatConverter_Initialize(
        converter, (IWICBitmapSource*)frame, &GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
  if (SUCCEEDED(hr)) {
    UINT stride = sheets[index].width * sizeof(DWORD);
    WICRect area = {0, 0, (INT)sheets[index].width, (INT)sheets[index].height};
    hr = IWICFormatConverter_CopyPixels(converter, &area, stride,
                                        stride * sheets[index].height,
                                        (BYTE*)sheets[index].pixels);
    if (SUCCEEDED(hr))
      strengthen_alpha(sheets[index].pixels,
                       sheets[index].width * sheets[index].height);
  }
  if (converter)
    IWICFormatConverter_Release(converter);
  if (frame)
    IWICBitmapFrameDecode_Release(frame);
  if (decoder)
    IWICBitmapDecoder_Release(decoder);
  if (stream)
    IWICStream_Release(stream);
  return hr;
}

BOOL load_sprites(void) {
  static BOOL loaded;
  if (loaded)
    return TRUE;
  HRESULT apartment = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
  if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
    return FALSE;

  IWICImagingFactory* factory = NULL;
  HRESULT hr =
      CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                       &IID_IWICImagingFactory, (void**)&factory);
  for (unsigned i = 0; i < ARRAYSIZE(sheets) && SUCCEEDED(hr); ++i)
    hr = decode(factory, i);
  if (factory)
    IWICImagingFactory_Release(factory);
  if (SUCCEEDED(apartment))
    CoUninitialize();
  loaded = SUCCEEDED(hr);
  return loaded;
}

SpriteFrame sprite_frame(SpriteKind kind, DWORD age) {
  const unsigned blip_order[] = {6, 5, 4, 3, 2, 1, 0, 7};
  unsigned index = age * sheets[kind].fps / 1000;
  if (kind == Newline)
    index %= sheets[kind].frames;
  if (index >= sheets[kind].frames) {
    SpriteFrame empty = {0};
    return empty;
  }
  if (kind == Blip)
    index = blip_order[index];
  unsigned size = sheets[kind].size;
  unsigned columns = sheets[kind].width / size;
  unsigned offset =
      size * ((index / columns) * sheets[kind].width + index % columns);
  SpriteFrame frame = {sheets[kind].pixels + offset, sheets[kind].width, size};
  return frame;
}
