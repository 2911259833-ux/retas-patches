/* Host-side scheduler tests use only their temporary profile. */
#include "src/render_settings.h"
static RenderSettings test_settings(void){RenderSettings s={1,2,1,1024,512,{0}};return s;}
#define render_settings test_settings
#include "src/engine.c"
#include "../../retas-devkit/plugin.h"

static BOOL WINAPI register_test_service(const char *name,void *value){
    if(!strcmp(name,RETAS_BACKGROUND_PROVIDER))return TRUE;
    if(strcmp(name,RETAS_BACKGROUND_TASKS))return FALSE;
    BindBackgroundTasks(value);return TRUE;
}
static unsigned __stdcall cancel_active(void *unused){
    for(int i=0;i<200;++i){
        Sleep(25);
        DWORD ticket=InterlockedCompareExchange((volatile LONG*)&taskTicket,0,0);
        if(ticket && tasks->acquire(ticket,NULL)==TaskGranted){
            tasks->cancel(ticket);trace("test-cancel",0,ticket);return 0;
        }
    }
    return 1;
}

int wmain(int argc,wchar_t** argv){
    if(argc==2){
        if(wcslen(argv[1])>=MAX_PATH)return 2;
        WCHAR module[MAX_PATH];
        if(GetEnvironmentVariableW(L"STYLOS_QA_TASKS",module,MAX_PATH)){
            HMODULE dll=LoadLibraryW(module);
            RetasInit init=dll?(RetasInit)GetProcAddress(dll,"RetasPluginInit"):NULL;
            RetasHost h={sizeof h,1,NULL,register_test_service};RetasPlugin p={sizeof p,1};
            if(!init || !init(&h,&p) || !tasks)return 3;
            if(GetEnvironmentVariableW(L"STYLOS_QA_CANCEL",NULL,0)){
                uintptr_t thread=_beginthreadex(NULL,0,cancel_active,NULL,0,NULL);
                if(!thread)return 4;CloseHandle((HANDLE)thread);
            }
        }
        wcscpy(scene,argv[1]);InterlockedIncrement(&revision);return (int)monitor(NULL);
    }
    if((argc!=4 && argc!=7)||wcscmp(argv[1],L"--serve"))return 2;
    DWORD parent=wcstoul(argv[2],NULL,10),session=wcstoul(argv[3],NULL,10);WCHAR name[100];
    ipc_name(name,parent,session,L"ctl");HANDLE map=OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,name);
    MotionRequest* r=map?MapViewOfFile(map,FILE_MAP_ALL_ACCESS,0,0,sizeof(*r)):NULL;
    ipc_name(name,parent,session,L"go");HANDLE go=OpenEventW(SYNCHRONIZE,FALSE,name);
    ipc_name(name,parent,session,L"done");HANDLE done=OpenEventW(EVENT_MODIFY_STATE,FALSE,name);
    HANDLE waits[]={go,OpenProcess(SYNCHRONIZE,FALSE,parent)};
    if(!r||!go||!done||!waits[1])return 2;
    while(WaitForMultipleObjects(2,waits,FALSE,INFINITE)==WAIT_OBJECT_0){
        trace("test-start",0,(int)GetCurrentProcessId());
        r->success=0;
        if(!GetEnvironmentVariableW(L"STYLOS_QA_FAIL",NULL,0)){
            Sleep(1800);trace("test-complete",0,(int)GetCurrentProcessId());r->success=1;
        }
        SetEvent(done);
    }
    return 0;
}
