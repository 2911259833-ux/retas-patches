#pragma once
#include <commctrl.h>
#include "motion_ipc.h"
#include "../../../retas-devkit/background_tasks.h"
static const RetasBackgroundTasks *tasks;
static DWORD taskTicket; /* owned by monitor; notice updates use serviceLock */


enum { NoticeIdle,NoticeStarting,NoticeRunning,NoticeDone,NoticeCancelled,NoticeFailed,NoticeLive,NoticeLiveDone };
typedef struct {LONG kind,done,total,hits,native;ULONGLONG time;} RenderNotice;
static RenderNotice notice,completedNotice;
static SRWLOCK noticeLock=SRWLOCK_INIT;
static HWND progressLabel;
// A command-line sheet can attach the standalone label before plugin init.
EXPORT void __cdecl BindBackgroundTasks(const RetasBackgroundTasks *service){
    tasks=service;
    if(IsWindow(progressLabel)){KillTimer(progressLabel,1);DestroyWindow(progressLabel);progressLabel=NULL;}
}
#include "../../background-tasks/status_pane.h"

static void report_progress(LONG kind,LONG done,LONG total,LONG hits,LONG native){
    if(tasks){
        if(kind==NoticeRunning || kind==NoticeDone){
            WCHAR detail[140];
            swprintf(detail,140,L"%ls  %ld / %ld   缓存命中 %ld   原生回退 %ld",
                kind==NoticeDone?L"已完成":L"渲染",done,total,hits,native);
            tasks->progress((DWORD)InterlockedCompareExchange((volatile LONG*)&taskTicket,0,0),done,total,detail);
        }
        return;
    }
    AcquireSRWLockExclusive(&noticeLock);
    notice=(RenderNotice){kind,done,total,hits,native,GetTickCount64()};
    if(kind==NoticeStarting)completedNotice=(RenderNotice){0};
    if(kind==NoticeDone)completedNotice=notice;
    ReleaseSRWLockExclusive(&noticeLock);
}
static void CALLBACK paint_progress(HWND label,UINT msg,UINT_PTR timer,DWORD elapsed){
    (void)msg;(void)timer;(void)elapsed;
    AcquireSRWLockShared(&noticeLock);RenderNotice n=notice;
    if((n.kind==NoticeLive||n.kind==NoticeLiveDone)&&GetTickCount64()-n.time>3000)n=completedNotice;
    ReleaseSRWLockShared(&noticeLock);
    if(n.kind==NoticeIdle||((n.kind==NoticeCancelled||n.kind==NoticeFailed)
        &&GetTickCount64()-n.time>3000)){
        if(GetWindowLongW(label,GWL_STYLE)&WS_VISIBLE){
            ShowWindow(label,SW_HIDE);fit_progress_pane(GetParent(label),0);
        }
        return;
    }
    WCHAR text[140];const WCHAR* format=NULL;
    switch(n.kind){
    case NoticeStarting:format=L"动检预渲染开始";break;
    case NoticeRunning:format=n.total?L"动检预渲染  %ld / %ld   缓存命中 %ld":L"动检预渲染  正在检查胶片";break;
    case NoticeDone:format=n.native?L"预渲染结束  %ld / %ld   缓存命中 %ld   原生回退 %ld":L"预渲染完成  %ld / %ld   缓存命中 %ld";break;
    case NoticeCancelled:format=L"动检预渲染已中断";break;
    case NoticeLive:format=L"前台动检  第 %ld 帧   胶片 %ld / %ld";break;
    case NoticeLiveDone:format=L"前台动检  第 %ld 帧已就绪";break;
    default:format=L"动检预渲染失败";break;
    }
    swprintf(text,140,format,n.done,n.total,n.hits,n.native);
    HWND bar=GetParent(label);RECT rect,client;
    fit_progress_pane(bar,status_text_width(label,text)+8);
    if(!SendMessageW(bar,SB_GETRECT,0,(LPARAM)&rect))GetClientRect(bar,&rect);
    GetClientRect(bar,&client);rect.right=min(rect.right,client.right);
    WCHAR old[140];GetWindowTextW(label,old,140);if(wcscmp(old,text))SetWindowTextW(label,text);
    SetWindowPos(label,HWND_TOP,rect.left+3,rect.top,max(0,rect.right-rect.left-3),rect.bottom-rect.top,
                 SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
static BOOL CALLBACK attach_bar(HWND bar,LPARAM unused){
    WCHAR cls[64];GetClassNameW(bar,cls,64);
    if(_wcsicmp(cls,L"msctls_statusbar32")||GetDlgCtrlID(bar)!=101)return TRUE;
    progressLabel=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|SS_LEFT|SS_CENTERIMAGE|SS_NOPREFIX|SS_ENDELLIPSIS,
                                  0,0,1,1,bar,NULL,GetModuleHandleW(NULL),NULL);
    if(progressLabel){
        progressFirstEdge=-1;
        SetWindowLongPtrW(bar,GWL_STYLE,GetWindowLongPtrW(bar,GWL_STYLE)|WS_CLIPCHILDREN);
        SendMessageW(progressLabel,WM_SETFONT,SendMessageW(bar,WM_GETFONT,0,0),FALSE);
        SetTimer(progressLabel,1,150,paint_progress);
    }
    return FALSE;
}
static BOOL CALLBACK find_bar(HWND window,LPARAM unused){EnumChildWindows(window,attach_bar,0);return !progressLabel;}
static void attach_progress(void){
    if(tasks)return;
    if(!IsWindow(progressLabel)){progressLabel=NULL;EnumThreadWindows(GetCurrentThreadId(),find_bar,0);}
}

typedef struct {HANDLE process,map,go,done;MotionRequest* r;DWORD session,bg;BOOL managed;} HostService;
static HostService hostService;
static SRWLOCK serviceLock=SRWLOCK_INIT;
static LONG serialNumber;
static DWORD celOwner;
static DWORD completedBg;static int completedBgResult;
static void stop_service(void){
    HostService* s=&hostService;
    if(s->process){if(WaitForSingleObject(s->process,0)==WAIT_TIMEOUT)TerminateProcess(s->process,23);CloseHandle(s->process);}
    if(s->r)UnmapViewOfFile(s->r);
    if(s->map)CloseHandle(s->map);if(s->go)CloseHandle(s->go);if(s->done)CloseHandle(s->done);
    memset(s, 0, sizeof(*s));
    celOwner = 0;
}
static BOOL connect_service(const TaskBudget *grant){
    HostService* s=&hostService;
    if(s->process && s->managed==(grant!=NULL) && WaitForSingleObject(s->process,0)==WAIT_TIMEOUT)return TRUE;
    stop_service();DWORD parent=GetCurrentProcessId();s->session=InterlockedIncrement(&serialNumber);
    WCHAR name[100],exe[MAX_PATH],cmd[2*MAX_PATH];
    ipc_name(name,parent,s->session,L"ctl");
    s->map=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,sizeof(MotionRequest),name);
    if(!s->map)goto fail;
    s->r=MapViewOfFile(s->map,FILE_MAP_ALL_ACCESS,0,0,sizeof(MotionRequest));
    ipc_name(name,parent,s->session,L"go");s->go=CreateEventW(NULL,FALSE,FALSE,name);
    ipc_name(name,parent,s->session,L"done");s->done=CreateEventW(NULL,TRUE,FALSE,name);
    if(!s->r||!s->go||!s->done)goto fail;
    DWORD len=GetModuleFileNameW(NULL,exe,MAX_PATH);if(!len||len>=MAX_PATH)goto fail;
    WCHAR* leaf=wcsrchr(exe,L'\\');if(!leaf||leaf-exe>=MAX_PATH-20)goto fail;
    wcscpy(leaf,L"\\StylosRender64.exe");
    swprintf(cmd,2*MAX_PATH,L"\"%ls\" --serve %lu %lu",exe,(unsigned long)parent,(unsigned long)s->session);
    if(grant){
        size_t used=wcslen(cmd);
        if(swprintf(cmd+used,ARRAYSIZE(cmd)-used,L" %lu %lu %lu",grant->threads,grant->memory_mib,grant->disk_mib)<0)goto fail;
    }
    STARTUPINFOW si={sizeof(si)};PROCESS_INFORMATION pi={0};
    if(!CreateProcessW(exe,cmd,NULL,NULL,FALSE,CREATE_NO_WINDOW|BELOW_NORMAL_PRIORITY_CLASS,NULL,NULL,&si,&pi))goto fail;
    CloseHandle(pi.hThread);s->process=pi.hProcess;s->managed=grant!=NULL;return TRUE;
fail:stop_service();return FALSE;
}
static BOOL submit_request(DWORD command,const TaskBudget *grant){
    HostService* s=&hostService;
    s->r->version=MotionIpcVersion;s->r->command=command;
    s->r->warm_native_previews=InterlockedCompareExchange(&warmNativePreviews,0,0)!=0;
    s->r->cel_hits=s->r->cel_renders=s->r->paints=0;
    s->r->total=s->r->completed=s->r->cached=s->r->fallback=s->r->success=0;
    if(grant){
        RenderSettings settings={0};wcscpy(settings.directory,grant->directory);
        if(!ensure_render_cache(&settings,s->r->cache))return FALSE;
    }else if(!cache_dir(s->r->cache))return FALSE;
    ResetEvent(s->done);return SetEvent(s->go);
}
// The monitor keeps its own process handle while a grant is outstanding.
static void retire_renderer(HANDLE *owner){
    if(!*owner)return;
    AcquireSRWLockExclusive(&serviceLock);
    if(hostService.process && GetProcessId(*owner)==GetProcessId(hostService.process))stop_service();
    ReleaseSRWLockExclusive(&serviceLock);
    WaitForSingleObject(*owner,INFINITE);CloseHandle(*owner);*owner=NULL;
}
static DWORD start_renderer(const wchar_t* sheet,const TaskBudget *grant,HANDLE *owner,DWORD idleRequired,BOOL *deferred){
    DWORD result=0;AcquireSRWLockExclusive(&serviceLock);
    if(grant){
        if((lastForegroundTick && GetTickCount()-(DWORD)lastForegroundTick<=1500) || idle_ms()<idleRequired){
            *deferred=TRUE;
            tasks->set_ready(taskTicket,FALSE);
            ReleaseSRWLockExclusive(&serviceLock);return 0;
        }
        stop_service();
    }
    if(connect_service(grant)){
        if(grant && !DuplicateHandle(GetCurrentProcess(),hostService.process,GetCurrentProcess(),owner,SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,0)){
            HANDLE failed=hostService.process;hostService.process=NULL;stop_service();
            TerminateProcess(failed,23);ReleaseSRWLockExclusive(&serviceLock);
            WaitForSingleObject(failed,INFINITE);CloseHandle(failed);return 0;
        }
        MotionRequest* r=hostService.r;DWORD n=GetEnvironmentVariableW(L"APPDATA",r->preferences,MAX_PATH);
        const wchar_t tail[]=L"\\CELSYS\\RETAS STUDIO\\Stylos\\2.0\\Preference";
        if(n&&n+sizeof(tail)/sizeof(*tail)<=MAX_PATH){
            wcscat(r->preferences,tail);wcscpy(r->sheet,sheet);
            if(submit_request(MotionSaved,grant)){
                result=hostService.bg=InterlockedIncrement(&serialNumber);
                trace("start-worker",0,GetProcessId(hostService.process));
                report_progress(NoticeStarting,0,0,0,0);
            }
        }
    }
    ReleaseSRWLockExclusive(&serviceLock);if(!result)retire_renderer(owner);return result;
}
// Called under serviceLock after the completion event has been signalled.
static int finish_saved(HostService* s){
    int result=s->r->success?0:1;
    report_progress(result?NoticeFailed:NoticeDone,s->r->completed,s->r->total,s->r->cached,s->r->fallback);
    s->bg=0;return result;
}
// -1 while running, 23 if a newer foreground request took precedence.
static int poll_saved(DWORD job,BOOL cancel){
    int result=-1;AcquireSRWLockExclusive(&serviceLock);HostService* s=&hostService;
    if(job!=s->bg)result=job==completedBg?completedBgResult:23;
    else if(WaitForSingleObject(s->done,0)==WAIT_OBJECT_0){
        result=finish_saved(s);
    }else if(cancel||WaitForSingleObject(s->process,0)==WAIT_OBJECT_0){
        result=cancel?23:1;stop_service();report_progress(cancel?NoticeCancelled:NoticeFailed,0,0,0,0);
    }else report_progress(NoticeRunning,s->r->completed,s->r->total,s->r->cached,s->r->fallback);
    ReleaseSRWLockExclusive(&serviceLock);return result;
}

// Single-cel tasks share the renderer with exposures and playback. Never hold
// serviceLock while waiting for worker I/O. A foreground request can preempt
// this lease simply by replacing the managed service.
EXPORT BOOL __cdecl CachedCelRendererReady(void) {
  if (!TryAcquireSRWLockShared(&serviceLock))
    return FALSE;
  BOOL ready = !hostService.bg && !celOwner;
  ReleaseSRWLockShared(&serviceLock);
  return ready;
}
EXPORT BOOL __cdecl PrepareCachedCelWithPath(const WCHAR* path, DWORD ticket,
                                             const TaskBudget* grant,
                                             WCHAR* published) {
  if (!tasks || !grant || !path || wcslen(path) >= MAX_PATH)
    return FALSE;
  if (!TryAcquireSRWLockExclusive(&serviceLock)) {
    trace("cel-busy", ticket, 0);
    return FALSE;
  }
  BOOL submitted = FALSE;
  if (!hostService.bg && (!celOwner || celOwner == ticket) &&
      connect_service(grant)) {
    MotionRequest* r = hostService.r;
    DWORD n = GetEnvironmentVariableW(L"APPDATA", r->preferences, MAX_PATH);
    const WCHAR suffix[] = L"\\CELSYS\\RETAS STUDIO\\Stylos\\2.0\\Preference";
    if (n && n + ARRAYSIZE(suffix) <= MAX_PATH) {
      wcscat(r->preferences, suffix);
      wcscpy(r->sheet, path);
      r->sources[0][0] = 0;
      submitted = submit_request(MotionOneCel, grant);
      if (submitted)
        celOwner = ticket;
    }
  }
  ReleaseSRWLockExclusive(&serviceLock);
  if (!submitted) {
    trace("cel-deferred", ticket, GetLastError());
    return FALSE;
  }
  trace("cel-submit", ticket, 0);
  ULONGLONG start = GetTickCount64();
  for (;;) {
    Sleep(20);
    TaskState state = tasks->acquire(ticket, NULL);
    AcquireSRWLockExclusive(&serviceLock);
    BOOL ours = celOwner == ticket;
    BOOL done =
        ours && WaitForSingleObject(hostService.done, 0) == WAIT_OBJECT_0;
    BOOL ok = done && hostService.r->success;
    if (ok && published)
      lstrcpynW(published, hostService.r->sources[0], MAX_PATH);
    BOOL failed = ours && !done &&
                  (state == TaskStopping || state == TaskCancelled ||
                   GetTickCount64() - start > 120000 ||
                   WaitForSingleObject(hostService.process, 0) != WAIT_TIMEOUT);
    if (done)
      trace("cel-done", ticket, hostService.r->success);
    if (failed) {
      DWORD code = 0;
      GetExitCodeProcess(hostService.process, &code);
      trace("cel-stop", ticket, (int)code);
    }
    if (failed)
      stop_service();
    ReleaseSRWLockExclusive(&serviceLock);
    if (!ours || done || failed)
      return ok;
  }
}
EXPORT BOOL __cdecl PrepareCachedCel(const WCHAR* path,DWORD ticket,const TaskBudget* grant){
  return PrepareCachedCelWithPath(path,ticket,grant,NULL);
}
EXPORT void __cdecl ReleaseCachedCel(DWORD ticket) {
  AcquireSRWLockExclusive(&serviceLock);
  if (celOwner == ticket)
    stop_service();
  ReleaseSRWLockExclusive(&serviceLock);
}
