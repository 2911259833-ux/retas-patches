#include "visual_preferences.h"
static SRWLOCK sceneLock=SRWLOCK_INIT;
static wchar_t scene[MAX_PATH];
static volatile LONG revision,started,lastForegroundTick;
static DWORD idle_ms(void){DWORD owner=0;GetWindowThreadProcessId(GetForegroundWindow(),&owner);if(owner!=GetCurrentProcessId())return MAXDWORD;LASTINPUTINFO i={sizeof(i)};return GetLastInputInfo(&i)?GetTickCount()-i.dwTime:0;}
#include "render_service.h"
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
    wchar_t path[MAX_PATH]={0},folder[MAX_PATH];LONG seen=0;
    DWORD child=0;ProjectWatch watch={0};
    watch.directory=INVALID_HANDLE_VALUE;watch.pending.hEvent=CreateEventW(NULL,TRUE,FALSE,NULL);
    ULONGLONG since=0,lastPrune=0,launched=0;BOOL pending=FALSE;int retry=0;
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
            AcquireSRWLockShared(&sceneLock);wcscpy(path,scene);ReleaseSRWLockShared(&sceneLock);
            seen=gen;wcscpy(folder,path);wchar_t* slash=wcsrchr(folder,L'\\');if(slash)*slash=0;
            close_watch(&watch);
            if(watch.pending.hEvent){
                watch.directory=CreateFileW(folder,FILE_LIST_DIRECTORY,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,
                                            OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OVERLAPPED,NULL);
                if(watch.directory!=INVALID_HANDLE_VALUE)arm_watch(&watch);
            }
            changed=TRUE;
        }
        if(project_change(&watch))changed=TRUE;
        if(changed){pending=TRUE;since=now;retry=0;}
        DWORD idle=idle_ms();
        if(child){
            int code=poll_saved(child,changed||now-launched>900000);
            if(code>=0){
                child=0;trace("worker-exit",0,code);
                if(code&&retry<2){if(!changed)++retry;pending=TRUE;since=now;}
            }
        }
        BOOL ready=(!lastForegroundTick||GetTickCount()-(DWORD)lastForegroundTick>1500)
                   &&idle>=config.idle_seconds*1000&&now>=since+config.idle_seconds*1000;
        if(!child&&pending&&(opened||ready)){
            pending=FALSE;launched=now;child=start_renderer(path);if(!child)report_progress(NoticeFailed,0,0,0,0);
            if(!child&&retry<2){++retry;pending=TRUE;since=now;}
        }
        if(now-lastPrune>30000){
            wchar_t dir[MAX_PATH];
            if(cache_dir(dir)){
                HANDLE lock=cache_lock();
                if(lock){cache_trim(dir,(ULONGLONG)config.disk_mib<<20,0);ReleaseMutex(lock);CloseHandle(lock);}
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
EXPORT int __cdecl FrameDisplayed(void* bp){return 0;}
