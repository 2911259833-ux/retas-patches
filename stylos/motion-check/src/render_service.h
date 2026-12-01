#pragma once
#include <commctrl.h>
#include "motion_ipc.h"

enum { NoticeIdle,NoticeStarting,NoticeRunning,NoticeDone,NoticeCancelled,NoticeFailed,NoticeLive,NoticeLiveDone };
typedef struct {LONG kind,done,total,hits,native;ULONGLONG time;} RenderNotice;
static RenderNotice notice,completedNotice;
static SRWLOCK noticeLock=SRWLOCK_INIT;
static HWND progressLabel;
static int hostFirstEdge,progressFirstEdge=-1;

static int status_text_width(HWND window,const WCHAR* text){
    HDC dc=GetDC(window);if(!dc)return 0;
    HFONT font=(HFONT)SendMessageW(window,WM_GETFONT,0,0);
    HGDIOBJ previous=font?SelectObject(dc,font):NULL;
    SIZE size={0};GetTextExtentPoint32W(dc,text,(int)wcslen(text),&size);
    if(previous)SelectObject(dc,previous);ReleaseDC(window,dc);
    return size.cx;
}

// Grow the native first part along with the label, so the next host message
// starts after the progress text. Restore the host's edge when the label hides.
static void fit_progress_pane(HWND bar,int width){
    int edges[256];
    LRESULT count=SendMessageW(bar,SB_GETPARTS,ARRAYSIZE(edges),(LPARAM)edges);
    if(count<2||count>ARRAYSIZE(edges)||edges[0]<0){progressFirstEdge=-1;return;}
    if(edges[0]!=progressFirstEdge)hostFirstEdge=edges[0];
    int wanted=hostFirstEdge;
    if(width>hostFirstEdge){
        RECT client;GetClientRect(bar,&client);
        int end=edges[1]<0?client.right:min(edges[1],client.right);
        WCHAR next[256];LRESULT info=SendMessageW(bar,SB_GETTEXTLENGTHW,1,0);
        int reserve=max(0,(end-hostFirstEdge)/2);
        if(!(HIWORD(info)&SBT_OWNERDRAW)&&LOWORD(info)<ARRAYSIZE(next)){
            next[0]=0;SendMessageW(bar,SB_GETTEXTW,1,(LPARAM)next);
            reserve=status_text_width(bar,next)+8;
            if(SendMessageW(bar,SB_GETICON,1,0)>0)reserve+=GetSystemMetrics(SM_CXSMICON);
        }
        wanted=max(hostFirstEdge,min(width,end-reserve));
    }
    if(wanted!=edges[0]){
        edges[0]=wanted;
        if(SendMessageW(bar,SB_SETPARTS,count,(LPARAM)edges))progressFirstEdge=wanted;
    }
}
static void report_progress(LONG kind,LONG done,LONG total,LONG hits,LONG native){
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
    if(!IsWindow(progressLabel)){progressLabel=NULL;EnumThreadWindows(GetCurrentThreadId(),find_bar,0);}
}

typedef struct {HANDLE process,map,go,done;MotionRequest* r;DWORD session,bg;} HostService;
static HostService hostService;
static SRWLOCK serviceLock=SRWLOCK_INIT;
static LONG serialNumber;
static DWORD completedBg;static int completedBgResult;
static void stop_service(void){
    HostService* s=&hostService;
    if(s->process){if(WaitForSingleObject(s->process,0)==WAIT_TIMEOUT)TerminateProcess(s->process,23);CloseHandle(s->process);}
    if(s->r)UnmapViewOfFile(s->r);
    if(s->map)CloseHandle(s->map);if(s->go)CloseHandle(s->go);if(s->done)CloseHandle(s->done);
    memset(s,0,sizeof(*s));
}
static BOOL connect_service(void){
    HostService* s=&hostService;
    if(s->process&&WaitForSingleObject(s->process,0)==WAIT_TIMEOUT)return TRUE;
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
    STARTUPINFOW si={sizeof(si)};PROCESS_INFORMATION pi={0};
    if(!CreateProcessW(exe,cmd,NULL,NULL,FALSE,CREATE_NO_WINDOW|BELOW_NORMAL_PRIORITY_CLASS,NULL,NULL,&si,&pi))goto fail;
    CloseHandle(pi.hThread);s->process=pi.hProcess;return TRUE;
fail:stop_service();return FALSE;
}
static BOOL submit_request(DWORD command){
    HostService* s=&hostService;
    s->r->version=MotionIpcVersion;s->r->command=command;
    s->r->cel_hits=s->r->cel_renders=s->r->paints=0;
    s->r->total=s->r->completed=s->r->cached=s->r->fallback=s->r->success=0;
    if(!cache_dir(s->r->cache))return FALSE;
    ResetEvent(s->done);return SetEvent(s->go);
}
static DWORD start_renderer(const wchar_t* sheet){
    DWORD result=0;AcquireSRWLockExclusive(&serviceLock);
    if(connect_service()){
        MotionRequest* r=hostService.r;DWORD n=GetEnvironmentVariableW(L"APPDATA",r->preferences,MAX_PATH);
        const wchar_t tail[]=L"\\CELSYS\\RETAS STUDIO\\Stylos\\2.0\\Preference";
        if(n&&n+sizeof(tail)/sizeof(*tail)<=MAX_PATH){
            wcscat(r->preferences,tail);wcscpy(r->sheet,sheet);
            if(submit_request(MotionSaved)){
                result=hostService.bg=InterlockedIncrement(&serialNumber);
                trace("start-worker",0,GetProcessId(hostService.process));
                report_progress(NoticeStarting,0,0,0,0);
            }
        }
    }
    ReleaseSRWLockExclusive(&serviceLock);return result;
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
