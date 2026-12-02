#pragma once
#include <windows.h>
#include <wchar.h>

// Both sides use fixed-width fields. Handles and pointers never cross the ABI.
enum {
  MotionIpcVersion = 6,
  MotionSaved = 1,
  MotionLive = 2,
  MotionOneCel = 3,
  MotionMaxSources = 128
};
typedef struct {
    DWORD version,command,serial,success,width,height,background,bank,shadow,show_all,darken,missing,count;
    volatile LONG total,completed,cached,fallback,cel_hits,cel_renders,paints;
    WCHAR sheet[MAX_PATH],cache[MAX_PATH],preferences[MAX_PATH];
    WCHAR sources[MotionMaxSources][MAX_PATH];
    DWORD snapshot;BYTE dirty[MotionMaxSources];
    BYTE digests[MotionMaxSources][32],context[3][32];
    DWORD warm_native_previews;
} MotionRequest;
static void ipc_name(WCHAR name[100],DWORD parent,DWORD session,const WCHAR* part){
    swprintf(name,100,L"Local\\RETAS.Motion.%lu.%lu.%ls",(unsigned long)parent,(unsigned long)session,part);
}

static void dirty_name(WCHAR name[100],DWORD parent,DWORD serial,DWORD index){
    swprintf(name,100,L"Local\\RETAS.Motion.Paint.%lu.%lu.%lu",(unsigned long)parent,(unsigned long)serial,(unsigned long)index);
}

static void surface_name(WCHAR name[100],DWORD parent,DWORD session,DWORD request){
    swprintf(name,100,L"Local\\RETAS.Motion.Screen.%lu.%lu.%lu",(unsigned long)parent,(unsigned long)session,(unsigned long)request);
}
