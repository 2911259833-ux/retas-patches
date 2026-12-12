#define COBJMACROS
// clang-format off
#include <windows.h>  // Required before the dependent Windows headers.
// clang-format on

#include <d3d11.h>
#include <dxgi.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  IDXGISwapChain* swap;
  ID3D11Texture2D* buffer;
  UINT width, height;
} ToolbarFrame;

// The ATS editor owns all toolbar windows on its UI thread.
static ID3D11Device* device;
static ID3D11DeviceContext* context;
static IDXGIFactory* factory;
static HMODULE d3d11_module;
static int surfaces;

static void release_device(void) {
  if (factory)
    IDXGIFactory_Release(factory);
  if (context)
    ID3D11DeviceContext_Release(context);
  if (device)
    ID3D11Device_Release(device);
  if (d3d11_module)
    FreeLibrary(d3d11_module);
  factory = NULL;
  context = NULL;
  device = NULL;
  d3d11_module = NULL;
}

static HRESULT open_device(void) {
  if (device)
    return S_OK;
  d3d11_module =
      LoadLibraryExW(L"d3d11.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!d3d11_module)
    return HRESULT_FROM_WIN32(GetLastError());
  PFN_D3D11_CREATE_DEVICE create =
      (PFN_D3D11_CREATE_DEVICE)(void*)GetProcAddress(d3d11_module,
                                                     "D3D11CreateDevice");
  IDXGIDevice* graphics = NULL;
  IDXGIAdapter* adapter = NULL;
  HRESULT result = create ? create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                                   D3D11_SDK_VERSION, &device, NULL, &context)
                          : E_NOTIMPL;
  if (SUCCEEDED(result))
    result = ID3D11Device_QueryInterface(device, &IID_IDXGIDevice,
                                         (void**)&graphics);
  if (SUCCEEDED(result))
    result = IDXGIDevice_GetAdapter(graphics, &adapter);
  if (SUCCEEDED(result))
    result =
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory, (void**)&factory);
  if (adapter)
    IDXGIAdapter_Release(adapter);
  if (graphics)
    IDXGIDevice_Release(graphics);
  if (FAILED(result))
    release_device();
  return result;
}

__declspec(dllexport) HRESULT WINAPI AtsToolbarCreate(HWND window, UINT width,
                                                      UINT height,
                                                      ToolbarFrame** target) {
  *target = NULL;
  HRESULT result = open_device();
  if (FAILED(result))
    return result;
  ToolbarFrame* frame = calloc(1, sizeof *frame);
  if (!frame) {
    if (!surfaces)
      release_device();
    return E_OUTOFMEMORY;
  }
  DXGI_SWAP_CHAIN_DESC description = {0};
  description.BufferDesc.Width = width;
  description.BufferDesc.Height = height;
  description.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  description.SampleDesc.Count = 1;
  description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  description.BufferCount = 2;
  description.OutputWindow = window;
  description.Windowed = TRUE;
  // The blit-model HWND permits GDI fallback on the same window after failure.
  description.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
  result = IDXGIFactory_CreateSwapChain(factory, (IUnknown*)device,
                                        &description, &frame->swap);
  if (FAILED(result)) {
    free(frame);
    if (!surfaces)
      release_device();
    return result;
  }
  IDXGIFactory_MakeWindowAssociation(factory, window, DXGI_MWA_NO_ALT_ENTER);
  frame->width = width;
  frame->height = height;
  ++surfaces;
  *target = frame;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI AtsToolbarPresent(ToolbarFrame* frame,
                                                       UINT width, UINT height,
                                                       const void* pixels,
                                                       UINT pitch) {
  HRESULT result;
  if (frame->width != width || frame->height != height) {
    if (frame->buffer)
      ID3D11Texture2D_Release(frame->buffer);
    frame->buffer = NULL;
    result = IDXGISwapChain_ResizeBuffers(frame->swap, 0, width, height,
                                          DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(result))
      return result;
    frame->width = width;
    frame->height = height;
  }
  if (!frame->buffer) {
    result = IDXGISwapChain_GetBuffer(frame->swap, 0, &IID_ID3D11Texture2D,
                                      (void**)&frame->buffer);
    if (FAILED(result))
      return result;
  }
  ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource*)frame->buffer,
                                        0, NULL, pixels, pitch, 0);
  return IDXGISwapChain_Present(frame->swap, 1, DXGI_PRESENT_DO_NOT_WAIT);
}

__declspec(dllexport) void WINAPI AtsToolbarClose(ToolbarFrame* frame) {
  if (frame->buffer)
    ID3D11Texture2D_Release(frame->buffer);
  IDXGISwapChain_Release(frame->swap);
  free(frame);
  if (!--surfaces)
    release_device();
}

// Upload one premultiplied search frame. The system blends it with the desktop
// without asking the editor to read or redraw any of the pixels underneath.
__declspec(dllexport) BOOL WINAPI AtsRecentOverlay(HWND window, int width,
                                                   int height,
                                                   const void* pixels) {
  HDC screen = GetDC(NULL);
  if (!screen)
    return FALSE;
  HDC source = CreateCompatibleDC(screen);
  BITMAPINFO info = {0};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  void* data = NULL;
  HBITMAP bitmap =
      source ? CreateDIBSection(source, &info, DIB_RGB_COLORS, &data, NULL, 0)
             : NULL;
  HGDIOBJ previous = NULL;
  BOOL result = FALSE;
  if (bitmap && data) {
    memcpy(data, pixels, (size_t)width * height * 4);
    previous = SelectObject(source, bitmap);
    POINT origin = {0};
    SIZE size = {width, height};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    result = UpdateLayeredWindow(window, screen, NULL, &size, source, &origin,
                                 0, &blend, ULW_ALPHA);
  }
  if (previous)
    SelectObject(source, previous);
  if (bitmap)
    DeleteObject(bitmap);
  if (source)
    DeleteDC(source);
  ReleaseDC(NULL, screen);
  return result;
}
