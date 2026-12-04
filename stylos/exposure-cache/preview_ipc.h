#pragma once
#include <wchar.h>
#include <windows.h>

// Fixed-width shared layout between the x86 UI and the x64 renderer.
// One writer per message. Publish metadata, requests and completed pixels
// with InterlockedExchange; at most one frame request may be outstanding.
enum { PreviewVersion = 1, PreviewLayers = 100, PreviewTracks = 200 };
enum { PreviewOpening, PreviewReady, PreviewComplete, PreviewError };
typedef struct {
  DWORD version, exporting;
  WCHAR sheet[MAX_PATH], temporary[MAX_PATH], encoder[MAX_PATH];
  DWORD threads, memory_mib, disk_mib;
  WCHAR directory[MAX_PATH];
  LONG frames, fps, layers, width, height;
  WCHAR labels[PreviewTracks][64];
  BYTE enabled[PreviewTracks], selected[PreviewTracks];
  LONG frame;
  volatile LONG state, request, response, progress;
  WCHAR error[256];
} PreviewControl;
// Optional timeline mapping. The UI publishes the client size before a request;
// the renderer publishes the actual BGRX dimensions before its response.
// Older peers continue to exchange full-size frames.
typedef struct {
  LONG client_width, client_height, image_width, image_height;
} PreviewViewport;
static inline void preview_object(WCHAR name[96], DWORD pid, DWORD serial,
                                  DWORD exporting, const WCHAR* suffix) {
  swprintf(name, 96, L"Local\\StylosPreview1-%u-%u-%u-%ls", (unsigned)pid,
           (unsigned)serial, (unsigned)exporting, suffix);
}

// Optional editable-canvas client. Masks use the score's native column order.
typedef struct {
  LONG split, bank, interactive, groups, failed;
  BYTE included[100];
} TimelinePreview;
static inline void timeline_surface_name(WCHAR name[96], DWORD pid,
                                         DWORD serial, LONG request,
                                         unsigned group) {
  swprintf(name, 96, L"Local\\StylosTimeline-%u-%u-%u-%u", (unsigned)pid,
           (unsigned)serial, (unsigned)request, group);
}

typedef struct {
  unsigned count;
  struct {
    WCHAR path[MAX_PATH];
    DWORD color, opacity;
  } items[20];
} TimelineSkins;
