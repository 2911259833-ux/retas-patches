#include "src/render_settings.h"
static WCHAR qaRoot[MAX_PATH];
static RenderSettings qa_settings(void){RenderSettings s={1,6,1,1024,512,{0}};wcscpy(s.directory,qaRoot);return s;}
#define render_settings qa_settings
// Integration test needs an installed rcwCmn.dll and the matching 64-bit worker beside this EXE.
#include "src/engine.c"
#define CHECK(cond) do{if(!(cond)){fprintf(stderr,"failed line %d: %s\n",__LINE__,#cond);return 1;}}while(0)
static int check_notice(void){
    HMODULE cc=LoadLibraryW(L"comctl32.dll");CHECK(cc);
    typedef BOOL (WINAPI *Init)(const INITCOMMONCONTROLSEX*);
    INITCOMMONCONTROLSEX init={sizeof(init),ICC_BAR_CLASSES};
    CHECK(((Init)GetProcAddress(cc,"InitCommonControlsEx"))(&init));
    HWND frame=CreateWindowW(L"STATIC",L"test",WS_OVERLAPPED,0,0,600,100,NULL,NULL,NULL,NULL);
    HWND bar=CreateWindowW(STATUSCLASSNAMEW,L"Host text",WS_CHILD|WS_VISIBLE,0,0,600,20,frame,(HMENU)101,NULL,NULL);
    CHECK(frame&&bar);attach_bar(bar,0);CHECK(progressLabel);
    SendMessageW(bar,SB_SETTEXTW,0,(LPARAM)L"Host text");
    WCHAR text[140];report_progress(NoticeStarting,0,0,0,0);paint_progress(progressLabel,0,0,0);
    GetWindowTextW(progressLabel,text,140);CHECK(wcsstr(text,L"开始"));
    report_progress(NoticeRunning,3,9,2,0);paint_progress(progressLabel,0,0,0);
    GetWindowTextW(progressLabel,text,140);CHECK(wcsstr(text,L"3 / 9"));
    report_progress(NoticeDone,9,9,2,0);paint_progress(progressLabel,0,0,0);
    GetWindowTextW(progressLabel,text,140);CHECK(wcsstr(text,L"完成"));
    notice.time=GetTickCount64()-4000;paint_progress(progressLabel,0,0,0);
    CHECK(!(GetWindowLongW(progressLabel,GWL_STYLE)&WS_VISIBLE));
    SendMessageW(bar,SB_GETTEXTW,0,(LPARAM)text);CHECK(!wcscmp(text,L"Host text"));
    DestroyWindow(frame);progressLabel=NULL;return 0;
}
static int check_live(const wchar_t* clean){
    BYTE locals[512]={0};void* bp=locals+320;Frame* f=&current;
    f->fullw=f->fullh=32;f->all=1;f->snapshot=InterlockedIncrement(&serialNumber);f->nsources=1;
    V(bp,-0xe0)=0xffffff;V(bp,-0xa0)=2;
    wcscpy(f->sources[0].path,clean);BYTE digest[32];CHECK(file_digest(clean,digest)&&motion_source_key(clean,digest,f->sources[0].id));
    HANDLE map=NULL;BYTE* px=NULL;CHECK(request_live_pixels(bp,&map,&px));
    BYTE reference[4096];memcpy(reference,px,sizeof(reference));CHECK(px[1]>200);
    UnmapViewOfFile(px);CloseHandle(map);
    MotionSource tmp=f->sources[0];f->sources[1]=tmp;f->nsources=2;
    wcscpy(f->sources[0].path,L"C:\\in-memory-only.dga");f->snapshot=InterlockedIncrement(&serialNumber);
    HMODULE common=LoadLibraryW(L"rcwCmn.dll");CHECK(common);
    typedef void (__cdecl *CreateVM)(void*);typedef void* (__cdecl *GetVM)(void);
    typedef void* (__cdecl *NewRaster)(int);typedef void (THIS *InitRaster)(void*,void*,int,int,double);
    typedef void (THIS *PutColor)(void*,DWORD);
    DWORD params[4]={0,0,0,0};
    ((CreateVM)GetProcAddress(common,"?rcCreateVirtualMemory@@YAXPAU_CREATEVMPARAM@@@Z"))(params);
    void* vm=((GetVM)GetProcAddress(common,"?rcGetVirtualMemory@@YAPAVRCVirtualMemory@@XZ"))();
    void* raster=((NewRaster)GetProcAddress(common,"?CreateOffscreen@RCVOffscreen@@SAPAV1@H@Z"))(32);CHECK(vm&&raster);
    ((InitRaster)(*(void***)raster)[2])(raster,vm,32,32,72.0);
    ((MotionLockMethod)GetProcAddress(common,"?Lock@RCVOffscreen@@QAEXHHH@Z"))(raster,4,4,1);
    ((PutColor)GetProcAddress(common,"?SetColor@RCVOffscreen32Bit@@UAEXK@Z"))(raster,0xff0000ffu);
    ((MotionVoidMethod)GetProcAddress(common,"?Unlock@RCVOffscreen@@QAEXXZ"))(raster);
    CHECK(snapshot_live_paint(f,0,NULL,raster));
    ((Dispose)(*(void***)raster)[0])(raster,1);
    CHECK(request_live_pixels(bp,&map,&px));
    CHECK(hostService.r->paints==1&&hostService.r->cel_hits==1&&hostService.r->cel_renders==0);
    unsigned at=(4*32+4)*4;
    printf("new BGR %d %d %d; background %d %d %d\n",px[at],px[at+1],px[at+2],px[0],px[1],px[2]);
    CHECK(px[at+2]>240&&px[at+1]<16&&px[at]<16);
    CHECK(!memcmp(px,reference,at)&&!memcmp(px+at+4,reference+at+4,4096-at-4));
    HDC dc=GetDC(NULL);
    int sizes[]={16,32,64};
    for(int i=0;i<3;++i){
        int n=sizes[i];BITMAPINFO bi;bitmap_info(&bi,n,n);void* bits;
        HBITMAP bm=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,NULL,0);CHECK(bm);
        CHECK(blit_pixels(dc,bm,n,n,px,32,32));GdiFlush();CHECK(((BYTE*)bits)[1]>200);
        int seen=0;for(int y=max(0,n/8-1);y<min(n,n/8+3);++y)for(int x=max(0,n/8-1);x<min(n,n/8+3);++x)
            if(((BYTE*)bits)[(y*n+x)*4+2]>16)seen=1;
        CHECK(seen);DeleteObject(bm);
    }
    ReleaseDC(NULL,dc);UnmapViewOfFile(px);CloseHandle(map);
    // Same unsaved pixels at another preview size hit the volatile full-size frame.
    CHECK(request_live_pixels(bp,&map,&px));CHECK(hostService.r->cached==1&&hostService.r->paints==0);
    UnmapViewOfFile(px);CloseHandle(map);
    CloseHandle(f->sources[0].paint);stop_service();return 0;
}
// Pass a 32 x 32 opaque green PNG and an existing, disposable cache parent.
int wmain(int argc,wchar_t** argv){
    if(argc!=3)return 2;
    DWORD n=GetFullPathNameW(argv[2],MAX_PATH,qaRoot,NULL);
    if(!n||n>=MAX_PATH-120||GetFileAttributesW(qaRoot)==INVALID_FILE_ATTRIBUTES)return 2;
    if(check_notice())return 1;
    return check_live(argv[1]);
}
