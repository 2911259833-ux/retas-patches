#include "src/render_settings.h"
static WCHAR qaRoot[MAX_PATH];
static RenderSettings qa_settings(void){RenderSettings s={1,6,1,1024,512,{0}};wcscpy(s.directory,qaRoot);return s;}
#define render_settings qa_settings
// Integration test needs an installed rcwCmn.dll and the matching 64-bit worker beside this EXE.
#include "src/engine.c"
#define CHECK(cond) do{if(!(cond)){fprintf(stderr,"failed line %d: %s\n",__LINE__,#cond);return 1;}}while(0)
static int check_playback_block(void){
    BYTE src[4096],out[4096],packed[4200];
    for(unsigned i=0;i<sizeof(src);++i)src[i]=(BYTE)((i/32)^i);
    Header h={0};CHECK(encode_playback_block(&h,src,sizeof src,packed,sizeof packed));
    CHECK(h.magic==FrameLz4 && decode_playback_block(&h,packed,out,sizeof out));
    CHECK(!memcmp(src,out,sizeof out));
    CHECK(!decode_playback_block(&h,packed,out,sizeof(out)-4));
    packed[h.size/2]^=1;
    CHECK(!decode_playback_block(&h,packed,out,sizeof out));
    return 0;
}
static int check_attached_playback_bitmap(void){
    HMODULE common=LoadLibraryW(L"rcwCmn.dll");CHECK(common);
    typedef void(THIS *Attach)(void*,HBITMAP,int);
    typedef void*(THIS *Construct)(void*);
    Construct construct=(Construct)GetProcAddress(common,"??0RCBitmap@@QAE@XZ");
    Attach attach=(Attach)GetProcAddress(common,"?Attach@RCBitmap@@QAEXPAUHBITMAP__@@H@Z");
    DestroyBitmap destroy=(DestroyBitmap)GetProcAddress(common,"?Destroy@RCBitmap@@QAEXXZ");
    CHECK(construct && attach && destroy);
    HDC screen=GetDC(NULL);BITMAPINFO info;bitmap_info(&info,2,2);
    DWORD colors[]={0x102030,0x407080,0x908010,0x352050},got[4];
    for(int i=0;i<8;++i){
        DWORD object[10]={0};construct(object);HBITMAP device=CreateCompatibleBitmap(screen,2,2);
        CHECK(device && blit_pixels(screen,device,2,2,(BYTE*)colors,2,2));
        attach(object,device,1);
        CHECK(PTR(object,0x10)==device && GetDIBits(screen,device,0,2,got,&info,DIB_RGB_COLORS)==2);
        for(int pixel=0;pixel<4;++pixel)CHECK((got[pixel]&0xffffff)==colors[pixel]);
        destroy(object);
        // GetObjectType can still report OBJ_BITMAP for a retired handle on Windows.
        BITMAP retired;CHECK(!PTR(object,0x10) && !GetObjectW(device,sizeof(retired),&retired));
    }
    ReleaseDC(NULL,screen);return 0;
}
static int check_digest_revision(void){
    WCHAR path[MAX_PATH];CHECK(GetTempFileNameW(qaRoot,L"cel",0,path));
    BYTE before[32],after[32],actual[32];FILETIME original;DWORD written=0;
    for(BYTE value=1;value<=2;++value){
        HANDLE file=CreateFileW(path,GENERIC_WRITE|FILE_READ_ATTRIBUTES,0,NULL,OPEN_EXISTING,0,NULL);
        CHECK(file!=INVALID_HANDLE_VALUE&&WriteFile(file,&value,1,&written,NULL)&&written==1);
        if(value==2)CHECK(SetFileTime(file,NULL,NULL,&original));
        CloseHandle(file);
        if(value==1){
            WIN32_FILE_ATTRIBUTE_DATA attr;CHECK(GetFileAttributesExW(path,GetFileExInfoStandard,&attr));
            original=attr.ftLastWriteTime;CHECK(playback_digest(path,before));
        }
    }
    CHECK(playback_digest(path,after)&&file_digest(path,actual));
    CHECK(memcmp(before,after,32)&&!memcmp(after,actual,32));DeleteFileW(path);return 0;
}
static int check_notice(void){
    HMODULE cc=LoadLibraryW(L"comctl32.dll");CHECK(cc);
    typedef BOOL (WINAPI *Init)(const INITCOMMONCONTROLSEX*);
    INITCOMMONCONTROLSEX init={sizeof(init),ICC_BAR_CLASSES};
    CHECK(((Init)GetProcAddress(cc,"InitCommonControlsEx"))(&init));
    HWND frame=CreateWindowW(L"STATIC",L"test",WS_OVERLAPPED,0,0,600,100,NULL,NULL,NULL,NULL);
    HWND bar=CreateWindowW(STATUSCLASSNAMEW,L"Host text",WS_CHILD|WS_VISIBLE,0,0,600,20,frame,(HMENU)101,NULL,NULL);
    CHECK(frame&&bar);attach_bar(bar,0);CHECK(progressLabel);
    int parts[]={90,-1};
    CHECK(SendMessageW(bar,SB_SETPARTS,2,(LPARAM)parts));
    SendMessageW(bar,SB_SETTEXTW,0,(LPARAM)L"Host text");
    SendMessageW(bar,SB_SETTEXTW,1,(LPARAM)L"RETAS STUDIO Stylos");
    WCHAR text[140];report_progress(NoticeStarting,0,0,0,0);paint_progress(progressLabel,0,0,0);
    GetWindowTextW(progressLabel,text,140);CHECK(wcsstr(text,L"开始"));
    report_progress(NoticeRunning,3,9,2,0);paint_progress(progressLabel,0,0,0);
    GetWindowTextW(progressLabel,text,140);CHECK(wcsstr(text,L"3 / 9"));
    report_progress(NoticeDone,7,7,6,0);paint_progress(progressLabel,0,0,0);
    GetWindowTextW(progressLabel,text,140);CHECK(!wcscmp(text,L"预渲染完成  7 / 7   缓存命中 6"));
    RECT label,next;GetClientRect(progressLabel,&label);CHECK(label.right>=status_text_width(progressLabel,text));
    GetWindowRect(progressLabel,&label);MapWindowPoints(NULL,bar,(POINT*)&label,2);
    CHECK(SendMessageW(bar,SB_GETRECT,1,(LPARAM)&next)&&label.right<=next.left);
    notice.time=GetTickCount64()-4000;paint_progress(progressLabel,0,0,0);
    CHECK(GetWindowLongW(progressLabel,GWL_STYLE)&WS_VISIBLE);
    report_progress(NoticeLiveDone,1,0,0,0);
    notice.time=GetTickCount64()-4000;paint_progress(progressLabel,0,0,0);
    GetWindowTextW(progressLabel,text,140);CHECK(wcsstr(text,L"完成")&&wcsstr(text,L"7 / 7"));
    report_progress(NoticeIdle,0,0,0,0);paint_progress(progressLabel,0,0,0);
    CHECK(SendMessageW(bar,SB_GETPARTS,2,(LPARAM)parts)==2&&parts[0]==90&&parts[1]==-1);
    SendMessageW(bar,SB_GETTEXTW,0,(LPARAM)text);CHECK(!wcscmp(text,L"Host text"));
    SendMessageW(bar,SB_GETTEXTW,1,(LPARAM)text);CHECK(!wcscmp(text,L"RETAS STUDIO Stylos"));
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
    if(check_attached_playback_bitmap()||check_playback_block()||check_notice()||check_digest_revision())return 1;
    return check_live(argv[1]);
}
