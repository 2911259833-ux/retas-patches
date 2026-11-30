/* Host-side scheduler tests use only their temporary profile. */
#include "src/render_settings.h"
static RenderSettings test_settings(void){RenderSettings s={1,2,1,1024,512,{0}};return s;}
#define render_settings test_settings
#include "src/engine.c"
int wmain(int argc,wchar_t** argv){
    if(argc==2){
        if(wcslen(argv[1])>=MAX_PATH)return 2;
        wcscpy(scene,argv[1]);InterlockedIncrement(&revision);return (int)monitor(NULL);
    }
    if(argc!=4||wcscmp(argv[1],L"--serve"))return 2;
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
