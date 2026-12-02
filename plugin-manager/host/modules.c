#define UNICODE
#include <windows.h>
#include <wchar.h>
#include <string.h>
#include "modules.h"
#include "../../retas-devkit/modifiers.h"

LoadedPlugin *modules;
BOOL shortcutBackupEnabled, configBackupEnabled;
typedef struct Service {
    struct Service *next;
    char name[128];
    void *value;
} Service;
static Service *services;

static void *WINAPI lookup(const char *name) {
    for(Service *s=services;s;s=s->next) if(!strcmp(name,s->name))return s->value;
    return NULL;
}
BOOL SpaceModifierEnabled(void) {
    RetasSpaceEnabled enabled=(RetasSpaceEnabled)lookup(RETAS_SPACE_MODIFIER);
    return enabled && enabled();
}
static BOOL WINAPI provide(const char *name,void *value) {
    if(!name || !value || strlen(name)>=128 || lookup(name))return FALSE;
    Service *s=HeapAlloc(GetProcessHeap(),0,sizeof(*s));
    if(!s)return FALSE;
    strcpy(s->name,name);s->value=value;s->next=services;services=s;
    return TRUE;
}
static const RetasHost api={sizeof(RetasHost),RETAS_PLUGIN_ABI,lookup,provide};
typedef struct OptionalHook {
  struct OptionalHook* next;
  WCHAR section[32], key[96];
  RetasOptionalReady ready;
} OptionalHook;
static OptionalHook* optionalHooks;
static const WCHAR* loadingSection;
static DWORD moduleThread;
static BOOL WINAPI when_optional(const WCHAR* id, RetasOptionalReady ready) {
  if (GetCurrentThreadId() != moduleThread || !loadingSection || !ready ||
      !id || !*id || wcslen(id) > 64 ||
      wcsspn(id, L"abcdefghijklmnopqrstuvwxyz0123456789-") != wcslen(id))
    return FALSE;
  OptionalHook* hook = HeapAlloc(GetProcessHeap(), 0, sizeof(*hook));
  if (!hook)
    return FALSE;
  wcscpy(hook->section, loadingSection);
  wsprintfW(hook->key, L"Optional.%s", id);
  hook->ready = ready;
  hook->next = optionalHooks;
  optionalHooks = hook;
  return TRUE;
}
static BOOL modules_loaded(WCHAR* names) {
  while (*names) {
    WCHAR* next = wcschr(names, L',');
    if (next)
      *next++ = 0;
    LoadedPlugin* dep = modules;
    while (dep && wcscmp(dep->id, names))
      dep = dep->next;
    if (!dep)
      return FALSE;
    if (!next)
      break;
    names = next;
  }
  return TRUE;
}

void LoadModules(void) {
    static BOOL started;
    if(started)return;
    started=TRUE;
    moduleThread = GetCurrentThreadId();
    extern RetasShortcutsV2 shortcut_api_v2;
    provide(RETAS_SHORTCUT_SERVICE, &shortcut_api_v2.registration);
    provide(RETAS_SHORTCUT_SERVICE_V2, &shortcut_api_v2);
    provide(RETAS_OPTIONAL_DEPENDENCY, (void*)when_optional);
    WCHAR root[MAX_PATH],ini[MAX_PATH];
    DWORD n=GetModuleFileNameW(NULL,root,MAX_PATH);
    if(!n || n>=MAX_PATH)return;
    WCHAR *leaf=wcsrchr(root,L'\\');
    if(!leaf)return;
    leaf[1]=0;
    if(wcslen(root)+40>=MAX_PATH)return;
    wcscpy(ini,root);wcscat(ini,L".stylos-plugins\\modules.ini");
    shortcutBackupEnabled =
        GetPrivateProfileIntW(L"Features", L"ShortcutBackup", 0, ini) != 0;
    configBackupEnabled=GetPrivateProfileIntW(L"Features",L"ConfigBackup",0,ini)!=0;
    UINT count=GetPrivateProfileIntW(L"Modules",L"Count",0,ini);
    LoadedPlugin **tail=&modules;
    for(UINT i=0;i<count;i++){
        WCHAR section[32],path[MAX_PATH],message[160],id[96];
        wsprintfW(section,L"Module%u",i);
        if(!GetPrivateProfileStringW(section,L"Id",L"",id,ARRAYSIZE(id),ini))break;
        if(wcsspn(id,L"abcdefghijklmnopqrstuvwxyz0123456789-")!=wcslen(id) ||
           wcslen(root)+wcslen(id)+wcslen(L".stylos-plugins\\active\\\\module.dll")>=MAX_PATH)continue;
        wsprintfW(path,L"%s.stylos-plugins\\active\\%s\\module.dll",root,id);
        WCHAR required[32768];
        DWORD length = GetPrivateProfileStringW(
            section, L"Requires", L"", required, ARRAYSIZE(required), ini);
        if (length == ARRAYSIZE(required) - 1)
          continue;
        if (!modules_loaded(required)) {
          OutputDebugStringW(L"RETAS: prerequisite unavailable: ");
          OutputDebugStringW(id);
          continue;
        }
        LoadedPlugin *p=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*p));
        if(!p)break;
        wcscpy(p->id,id);
        GetPrivateProfileStringW(section,L"Title",L"",p->title,ARRAYSIZE(p->title),ini);
        p->legacyPage=GetPrivateProfileIntW(section,L"Page",0,ini);
        wsprintfW(message,L"RETAS.Stylos.Settings.%s",p->id);
        p->page=RegisterWindowMessageW(message);
        p->library=LoadLibraryExW(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
        RetasInit init=p->library?(RetasInit)GetProcAddress(p->library,"RetasPluginInit"):NULL;
        p->callbacks.size=sizeof(p->callbacks);p->callbacks.abi=RETAS_PLUGIN_ABI;
        extern UINT ShortcutCount(void);
        extern void DiscardShortcuts(UINT prior);
        UINT shortcutCount = ShortcutCount();
        Service *prior=services;
        OptionalHook* priorHooks = optionalHooks;
        loadingSection = section;
        if(init && init(&api,&p->callbacks) && p->callbacks.abi==RETAS_PLUGIN_ABI &&
           p->callbacks.size==sizeof(p->callbacks)){
            *tail=p;tail=&p->next;
        }else{
          while (optionalHooks != priorHooks) {
            OptionalHook* hook = optionalHooks;
            optionalHooks = hook->next;
            HeapFree(GetProcessHeap(), 0, hook);
          }
            OutputDebugStringW(L"RETAS: plugin initialization failed: ");OutputDebugStringW(path);
            DiscardShortcuts(shortcutCount);
            while(services!=prior){Service *s=services;services=s->next;HeapFree(GetProcessHeap(),0,s);}
            if(p->library)FreeLibrary(p->library);
            HeapFree(GetProcessHeap(),0,p);
        }
        loadingSection = NULL;
    }
    while (optionalHooks) {
      OptionalHook* hook = optionalHooks;
      optionalHooks = hook->next;
      WCHAR names[32768];
      DWORD len = GetPrivateProfileStringW(hook->section, hook->key, L"", names,
                                           ARRAYSIZE(names), ini);
      if (len && len < ARRAYSIZE(names) - 1 && names[0] == L'+' &&
          modules_loaded(names + 1))
        hook->ready(&api);
      HeapFree(GetProcessHeap(), 0, hook);
    }
}
int NativeTile(void *,void *,void *,void *,void *,void *,void *,void *);
static int tile(DWORD rva,BYTE *view,void *dst,void *src,void *origin,RECT *buffer,void *a,void *b,RECT *out){
#ifdef RETAS_TRACE_TILE
    extern void CanvasTrace(unsigned,int,int);
    CanvasTrace(1,rva==0x629d0,0);
#endif
    int ok=NativeTile((BYTE *)GetModuleHandleW(NULL)+rva,view,dst,src,origin,buffer,a,b);
#ifdef RETAS_TRACE_TILE
    CanvasTrace(2,0,0);
#endif
    if(ok)for(LoadedPlugin *p=modules;p;p=p->next)
        if(p->callbacks.canvas_tile)p->callbacks.canvas_tile(view,dst,src,buffer,out);
#ifdef RETAS_TRACE_TILE
    CanvasTrace(7,0,0);
#endif
    return ok;
}
int WINAPI CanvasScale(BYTE *v,void *d,void *s,void *o,RECT *b,RECT *src,RECT *out){
    return tile(0x61060,v,d,s,o,b,src,out,out);
}
int WINAPI CanvasRotate(BYTE *v,void *d,void *s,void *o,RECT *b,RECT *out,int block){
    return tile(0x629d0,v,d,s,o,b,out,(void *)block,out);
}
