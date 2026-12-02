#include "visual_preferences.h"
static SRWLOCK sceneLock=SRWLOCK_INIT;
static wchar_t scene[MAX_PATH];
static volatile LONG revision,started,lastForegroundTick,contentRevision;
static DWORD idle_ms(void){DWORD owner=0;GetWindowThreadProcessId(GetForegroundWindow(),&owner);if(owner!=GetCurrentProcessId())return MAXDWORD;LASTINPUTINFO i={sizeof(i)};return GetLastInputInfo(&i)?GetTickCount()-i.dwTime:0;}
#include "render_service.h"
#include "project_scan.h"
typedef struct {
    HANDLE directory;
    OVERLAPPED pending;
    DWORD changes[4096];
} ProjectWatch;
static void close_watch(ProjectWatch* watch){
    if(watch->directory!=INVALID_HANDLE_VALUE){
        DWORD ignored;
        CancelIo(watch->directory);
        GetOverlappedResult(watch->directory,&watch->pending,&ignored,TRUE);
        CloseHandle(watch->directory);
        watch->directory=INVALID_HANDLE_VALUE;
    }
}
static void arm_watch(ProjectWatch* watch){
    HANDLE event=watch->pending.hEvent;memset(&watch->pending,0,sizeof(watch->pending));watch->pending.hEvent=event;
    ResetEvent(event);
    if(!ReadDirectoryChangesW(watch->directory,watch->changes,sizeof(watch->changes),TRUE,
       FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_DIR_NAME|FILE_NOTIFY_CHANGE_SIZE|FILE_NOTIFY_CHANGE_LAST_WRITE,
       NULL,&watch->pending,NULL)){
        CloseHandle(watch->directory);watch->directory=INVALID_HANDLE_VALUE;
    }
}
static BOOL project_change(ProjectWatch* watch){
    if(watch->directory==INVALID_HANDLE_VALUE||WaitForSingleObject(watch->pending.hEvent,0)!=WAIT_OBJECT_0)return FALSE;
    DWORD bytes=0;
    BOOL changed=!GetOverlappedResult(watch->directory,&watch->pending,&bytes,FALSE)||!bytes;
    for(DWORD off=0;!changed&&off<bytes;){
        FILE_NOTIFY_INFORMATION* entry=(FILE_NOTIFY_INFORMATION*)((BYTE*)watch->changes+off);
        // A custom cache can live under the scene. Its files never invalidate the scene.
        const WCHAR* part=entry->FileName;const WCHAR* end=part+entry->FileNameLength/sizeof(WCHAR);
        BOOL cache=FALSE;
        while(part<end){
            const WCHAR* next=part;while(next<end&&*next!=L'\\')++next;
            if(next-part==sizeof(L"StylosMotionRender")/sizeof(WCHAR)-1&&!_wcsnicmp(part,L"StylosMotionRender",next-part)){cache=TRUE;break;}
            part=next<end?next+1:end;
        }
        changed=!cache;
        if(!entry->NextEntryOffset)break;off+=entry->NextEntryOffset;
    }
    arm_watch(watch);return changed;
}
static unsigned __stdcall monitor(void* ignored){
    wchar_t path[MAX_PATH]={0},folder[MAX_PATH]={0};LONG seen=0;
    TaskBudget grant={0};HANDLE owner=NULL;
    DWORD child=0;ProjectWatch watch={0};ProjectScan scan={0};
    BOOL useScan=wine_runtime();
    watch.directory=INVALID_HANDLE_VALUE;watch.pending.hEvent=CreateEventW(NULL,TRUE,FALSE,NULL);
    ULONGLONG since=0,lastPrune=0,launched=0;BOOL pending=FALSE,immediate=FALSE;int retry=0;
    RenderSettings config=render_settings();
    wchar_t root[MAX_PATH],prefs[3][MAX_PATH];FILETIME stamps[3]={0};DWORD visual[5]={0};
    const wchar_t* names[]={L"MotionCheckDlg",L"AppColor",L"AppVecSetting"};
    DWORD app=GetEnvironmentVariableW(L"APPDATA",root,MAX_PATH);BOOL monitorPrefs=app>0&&app<MAX_PATH;
    for(int i=0;monitorPrefs&&i<3;++i)monitorPrefs=swprintf(prefs[i],MAX_PATH,
        L"%ls\\CELSYS\\RETAS STUDIO\\Stylos\\2.0\\Preference\\Data\\%ls\\pref.pff",root,names[i])>0;
    if(monitorPrefs)visual_preferences(prefs[0],visual);
    for(;;){
        Sleep(250);
        const ULONGLONG now=GetTickCount64();
        LONG gen=InterlockedCompareExchange(&revision,0,0);BOOL changed=FALSE;
        RenderSettings next=render_settings();
        if(memcmp(&next,&config,sizeof(config))){config=next;changed=TRUE;lastPrune=0;AcquireSRWLockExclusive(&serviceLock);stop_service();ReleaseSRWLockExclusive(&serviceLock);}
        for(int i=0;monitorPrefs&&i<3;++i){
            WIN32_FILE_ATTRIBUTE_DATA attr={0};GetFileAttributesExW(prefs[i],GetFileExInfoStandard,&attr);
            if(!CompareFileTime(&attr.ftLastWriteTime,&stamps[i]))continue;
            if(i==0){
                DWORD nextVisual[5];if(!visual_preferences(prefs[0],nextVisual))continue;
                if(memcmp(visual,nextVisual,sizeof(visual))){memcpy(visual,nextVisual,sizeof(visual));changed=TRUE;}
            }else changed=TRUE;
            stamps[i]=attr.ftLastWriteTime;
        }
        BOOL opened=gen!=seen;
        if(opened){
            immediate=TRUE;
            AcquireSRWLockShared(&sceneLock);wcscpy(path,scene);ReleaseSRWLockShared(&sceneLock);
            seen=gen;wcscpy(folder,path);wchar_t* slash=wcsrchr(folder,L'\\');if(slash)*slash=0;
            close_watch(&watch);reset_scan(&scan);
            if(!useScan && watch.pending.hEvent){
                watch.directory=CreateFileW(folder,FILE_LIST_DIRECTORY,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,
                                            OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OVERLAPPED,NULL);
                if(watch.directory!=INVALID_HANDLE_VALUE)arm_watch(&watch);
            }
            changed=TRUE;
        }
        if(project_change(&watch))changed=TRUE;
        if(watch.directory==INVALID_HANDLE_VALUE && scan_changed(&scan,folder,GetTickCount64()))changed=TRUE;
        if(changed){InterlockedIncrement(&contentRevision);pending=TRUE;since=now;retry=0;}
        DWORD idle=idle_ms();
        BOOL foregroundQuiet=!lastForegroundTick || GetTickCount()-(DWORD)lastForegroundTick>1500;
        BOOL ready=foregroundQuiet && idle>=config.idle_seconds*1000 && now>=since+config.idle_seconds*1000;
        BOOL eligible=ready || (immediate && foregroundQuiet);
        if(taskTicket && !child)tasks->set_ready(taskTicket,eligible);
        TaskState state=taskTicket?tasks->acquire(taskTicket,eligible || child?&grant:NULL):TaskQueued;
        BOOL interrupted=state==TaskCancelled || state==TaskStopping;
        int code=-1;
        if(child){
            code=poll_saved(child,interrupted||changed||now-launched>900000);
        }else if(taskTicket && (changed || interrupted)){
            code=23;
        }
        if(code>=0){
            child=0;trace("worker-exit",0,code);
            if(taskTicket){
                retire_renderer(&owner);
                interrupted=tasks->finish(taskTicket,code==0?TaskDone:code==23?TaskCancelled:TaskFailed);
                tasks->release(taskTicket);
                InterlockedExchange((volatile LONG*)&taskTicket,0);
            }
            if(interrupted && !changed){pending=FALSE;immediate=FALSE;}
            else if(code && retry<2){if(!changed)++retry;pending=TRUE;since=now;}
        }
        BOOL launch=FALSE;
        BOOL observed=watch.directory!=INVALID_HANDLE_VALUE || scan.initialized;
        if(!child && !taskTicket && pending && observed && eligible){
            if(tasks){
                const WCHAR *leaf=wcsrchr(path,L'\\');WCHAR label[96]=L"后台曝光缓存 · ";
                lstrcpynW(label+wcslen(label),leaf?leaf+1:path,ARRAYSIZE(label)-(int)wcslen(label));
                DWORD ticket=tasks->enqueue(L"exposure-cache",label,0,0,0,0);
                InterlockedExchange((volatile LONG*)&taskTicket,ticket);
                if(ticket){pending=FALSE;state=tasks->acquire(ticket,foregroundQuiet?&grant:NULL);}
            }else {pending=FALSE;launch=TRUE;}
        }
        if(!child && (launch || (taskTicket && state==TaskGranted))){
            BOOL deferred=FALSE;
            launched=now;child=start_renderer(path,taskTicket?&grant:NULL,&owner,immediate?0:config.idle_seconds*1000,&deferred);
            if(deferred)continue;
            immediate=FALSE;
            if(!child){
                report_progress(NoticeFailed,0,0,0,0);
                if(taskTicket){
                    interrupted=tasks->finish(taskTicket,TaskFailed);tasks->release(taskTicket);
                    InterlockedExchange((volatile LONG*)&taskTicket,0);
                }
                if(!interrupted && retry<2){++retry;pending=TRUE;since=now;}
            }
        }
        if(now-lastPrune>30000){
            wchar_t dir[MAX_PATH];
            if(cache_dir(dir)){
                HANDLE lock=cache_lock();
                if(lock){cache_trim(dir,(ULONGLONG)config.disk_mib<<20,0,NULL);ReleaseMutex(lock);CloseHandle(lock);}
            }
            lastPrune=now;
        }
    }
}
EXPORT void __cdecl OpenSheet(void* doc){
    attach_progress();
    wchar_t path[MAX_PATH];if(!native_path((char*)doc+16,path)||!isext(path,L".sxf"))return;
    AcquireSRWLockExclusive(&sceneLock);wcscpy(scene,path);InterlockedIncrement(&revision);ReleaseSRWLockExclusive(&sceneLock);
    if(InterlockedCompareExchange(&started,1,0)==0){
        uintptr_t t=_beginthreadex(0,0,monitor,0,0,0);
        if(t)CloseHandle((HANDLE)t);else InterlockedExchange(&started,0);
    }
}
EXPORT int __cdecl FrameDisplayed(void* bp){
    if(measurePlayback)trace("frame-display",V(bp,-0x14),(int)GetTickCount());
    return 0;
}
