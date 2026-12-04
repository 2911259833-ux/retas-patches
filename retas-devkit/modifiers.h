#pragma once
#include "plugin.h"

/* UI-thread service for Stylos 2.6 canvas tools. Mask bits are Ctrl, Shift,
   Alt and Space. A zero action delegates to Stylos. Tool targets are FourCCs.
 */
// Modifier bits claimed by an active inspection chord for this native view.
#define RETAS_INSPECTION_MODIFIERS "retas.inspection-modifiers.v1"
typedef UINT (WINAPI* RetasInspectionModifiers)(BYTE* view);
#define RETAS_MODIFIERS "retas.modifiers.v1"
/* Same table, with LSEL scope and ModLineToggle resolution. */
#define RETAS_LINE_MODIFIERS "retas.modifiers.lines.v1"
#define RETAS_LINE_GESTURE_MODIFIERS "retas.modifiers.lines.v2"
enum {
  ModNative,
  ModNone,
  ModBrush,
  ModRotate,
  ModLights,
  ModToolParent,
  ModLayerParent,
  ModCommon,
  ModAuxCtrl,
  ModAuxShift,
  ModAuxAlt,
  ModAuxSpace,
  ModDragZoom,
  ModLineToggle,
  ModLineDraw,
  ModLineDrawToggle
};
enum { BrushCenter = 1, BrushLeft = 2, BrushMagnify = 4 };
typedef struct {
  DWORD(WINAPI* resolve)(BYTE* view, UINT mask);
  DWORD(WINAPI* brush_options)(void);
  BYTE*(WINAPI* selected)(BYTE* view);
  /* Register only after the dependent plugin has successfully initialized. */
  void(WINAPI* available)(DWORD action);
  UINT(WINAPI* pressed)(void);
} RetasModifiers;

/* Save brush geometry options on acceptance of the Stylos preferences dialog.
   The getter remains RetasModifiers.brush_options for v1 plugin compatibility.
 */
#define RETAS_BRUSH_OPTIONS_SAVE "retas.modifiers.save-brush-options.v1"
typedef BOOL(WINAPI* RetasSaveBrushOptions)(DWORD flags);
#define RETAS_SPACE_MODIFIER "retas.modifiers.space-enabled.v1"
typedef BOOL(WINAPI* RetasSpaceEnabled)(void);
