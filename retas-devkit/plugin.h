#pragma once
#include <windows.h>

/* Stylos 2.6 x86 in-process ABI. Init is called on the UI thread after the
   normal DLL load, never in DllMain. All callbacks and services last until exit. */
#define RETAS_PLUGIN_ABI 1
typedef struct RetasHost {
    DWORD size, abi;
    void *(WINAPI *service)(const char *name);
    BOOL (WINAPI *provide)(const char *name, void *value);
} RetasHost;
/* Register from RetasPluginInit on the UI thread. After all modules have
   initialized, the host calls ready once if the declared optionalRequires
   target is enabled, version-compatible and its required modules loaded. */
#define RETAS_OPTIONAL_DEPENDENCY "retas.optional-dependency.v1"
typedef void(WINAPI* RetasOptionalReady)(const RetasHost* host);
typedef BOOL(WINAPI* RetasWhenOptionalReady)(const WCHAR* id,
                                             RetasOptionalReady ready);
typedef struct RetasPlugin {
    DWORD size, abi;
    void (WINAPI *before_message)(HWND filter, UINT low, UINT high);
    void (WINAPI *message)(MSG *message);
    void (WINAPI *canvas_tile)(BYTE *view, void *bitmap, void *source, RECT *buffer, RECT *updated);
    /* Create an initially hidden child of dialog in the given client rectangle.
       Return NULL if this page is unavailable. Host shows/hides the returned HWND. */
    HWND (WINAPI *create_page)(HWND dialog, RECT area);
    /* Persist only when the outer dialog actually closes with OK. */
    void (WINAPI *accept_page)(HWND page);
    /* Optional: stage a value in a native host draft before its OK handler. */
    void (WINAPI *stage_page)(HWND page);
} RetasPlugin;
/* Commands linked to a native menu appear on the native Menu page. Tools
   are hold/release actions: the plugin owns dispatch and persistent storage.
   Chords use the low byte for VK, bits 8,9,10 for Ctrl,Shift,Alt.
   A zero VK with modifiers represents a modifier-only hold. */
#define RETAS_SHORTCUT_SERVICE "retas.shortcuts.v1"
typedef struct RetasToolShortcut {
  UINT command;
  const WCHAR* label;
  DWORD(WINAPI* read)(void);
  BOOL(WINAPI* valid)(DWORD chord);
  BOOL(WINAPI* save)(DWORD chord);
  DWORD defaultChord;
} RetasToolShortcut;
typedef struct RetasShortcuts {
  BOOL(WINAPI* link)(UINT command, const char* profileName);
  BOOL(WINAPI* tool)(const RetasToolShortcut* definition);
  /* Register a Tools row and dispatch its chord. The handler returns TRUE
     only if its control is available and the action was actually performed. */
  BOOL(WINAPI* control)(const RetasToolShortcut* definition,
                        BOOL(WINAPI* invoke)(const MSG*));
} RetasShortcuts;

/* Separate service name: v1 plugins keep their original table layout. Query
   on the Stylos UI thread. Pass 0 for editingCommand if there is no owner to
   exclude. DRAFT is available only while the native shortcut dialog is open. */
#define RETAS_SHORTCUT_SERVICE_V2 "retas.shortcuts.v2"
typedef enum { RETAS_KEYS_LIVE, RETAS_KEYS_DRAFT } RetasShortcutScope;
typedef enum {
  RETAS_KEY_UNAVAILABLE = -1,
  RETAS_KEY_FREE,
  RETAS_KEY_OCCUPIED
} RetasKeyStatus;
typedef enum {
  RETAS_KEY_COMMAND = 1,
  RETAS_KEY_NATIVE_TOOL,
  RETAS_KEY_PLUGIN
} RetasKeyKind;
typedef struct RetasKeyOwner {
  RetasKeyKind kind;
  UINT id;
  WCHAR label[128];
} RetasKeyOwner;
typedef enum {
  RETAS_ASSIGN_OK,
  RETAS_ASSIGN_CONFLICT,
  RETAS_ASSIGN_INVALID,
  RETAS_ASSIGN_UNAVAILABLE,
  RETAS_ASSIGN_SAVE_FAILED
} RetasAssignStatus;
typedef struct RetasShortcutsV2 {
  RetasShortcuts registration;
  RetasKeyStatus(WINAPI* query)(RetasShortcutScope scope, UINT editingCommand,
                                DWORD chord, RetasKeyOwner* owner);
  /* For a tool/control registered above. DRAFT stages until OK, LIVE calls
     the registered save callback. Both check the same table as query. */
  RetasAssignStatus(WINAPI* assign)(RetasShortcutScope scope, UINT command,
                                    DWORD chord, RetasKeyOwner* owner);
} RetasShortcutsV2;

typedef BOOL (WINAPI *RetasInit)(const RetasHost *, RetasPlugin *);
/* Export RetasPluginInit by this exact, undecorated name (see example .def). */
