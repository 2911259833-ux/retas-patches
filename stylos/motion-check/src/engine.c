
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <wincrypt.h>
#include <compressapi.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
#include "engine.h"

#define EXPORT __declspec(dllexport)
static volatile LONG warmNativePreviews;
EXPORT void __cdecl EnableNativePreviewCache(void){InterlockedExchange(&warmNativePreviews,1);}
#undef THIS
#define THIS __attribute__((thiscall))
#define V(p,k) (*(int*)((char*)(p)+(k)))
#define PTR(p,k) (*(void**)((char*)(p)+(k)))
#define CALLPTR(a,t) (*(t*)(uintptr_t)(a))
typedef void(THIS *PathText)(void*,char*);
typedef void(THIS *BmpCreate)(void*,HWND,int,int,int,int,int);
typedef void(THIS *DestroyBitmap)(void*);
typedef void(THIS *Dispose)(void*,int);
typedef void*(THIS *Probe)(void*,int,int,int,int,int,int,int,void*);
#include "playback_block.h"
#include "cache_space.h"
static BOOL native_path(void* obj,wchar_t path[MAX_PATH]){
    char raw[8192]={0};CALLPTR(0x9cfe94,PathText)(obj,raw);
    return raw[0] && MultiByteToWideChar(CP_ACP,0,raw,-1,path,MAX_PATH)>0;
}
static BOOL isext(const wchar_t* p,const wchar_t* ext){const wchar_t* e=wcsrchr(p,L'.');return e&&!_wcsicmp(e,ext);}
EXPORT int __cdecl MotionSettingsVersion(void){return 1;}
static BOOL cache_dir(wchar_t dir[MAX_PATH]){
    RenderSettings config=render_settings();
    return ensure_render_cache(&config,dir);
}
static void trace(const char* type,int frame,int value){
    wchar_t path[MAX_PATH];if(!GetEnvironmentVariableW(L"STYLOS_RENDER_TRACE",path,MAX_PATH))return;
    HANDLE f=CreateFileW(path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,0,OPEN_ALWAYS,0,0);
    if(f==INVALID_HANDLE_VALUE)return;char line[112];int n=snprintf(line,sizeof(line),"%lu %d %s %d %d\r\n",(unsigned long)GetCurrentProcessId(),-1,type,frame,value);
    DWORD wrote;WriteFile(f,line,n,&wrote,0);CloseHandle(f);
}
EXPORT int __cdecl Background(void){return 0;}
static __thread BOOL measurePlayback;
static BOOL wine_runtime(void){
    return GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"wine_get_version")!=NULL;
}
#include "scheduler.inc"
typedef struct {wchar_t path[MAX_PATH];BYTE id[32];} Dependency;
typedef struct {wchar_t path[MAX_PATH];BYTE id[32];HANDLE paint;} MotionSource;
typedef struct {
    Digest key;BOOL probing,valid,missing;unsigned count;Dependency deps[MaxFrameInputs];
    wchar_t file[MAX_PATH];int w,h,frame,fullw,fullh,all,capture;
    unsigned nsources;DWORD snapshot;BOOL live,dirtySheet;BYTE context[3][32];
    MotionSource sources[MaxFrameInputs];
} Frame;
static __thread Frame current;
#include "live_paint.h"
// A drawing is commonly held across many exposures. Reuse its hash only when
// the same file still has the same journal revision, with writers excluded.
typedef struct {
    DWORD volume;
    DWORD indexHigh,indexLow,sizeHigh,sizeLow;
    FILETIME writeTime;
    USN usn;
    BYTE digest[32];
} DrawingDigest;
static __thread DrawingDigest drawingDigests[512];
static __thread unsigned nextDigest;
#include "drawing_snapshot.h"
static BOOL playback_digest(const WCHAR* path,BYTE digest[32]){
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,
                            OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if(file==INVALID_HANDLE_VALUE)return file_digest(path,digest);
    if(wine_runtime()){
        BOOL ok=snapshot_digest(file,path,digest);
        if(!ok && SetFilePointer(file,0,NULL,FILE_BEGIN)!=INVALID_SET_FILE_POINTER)ok=digest_handle(file,digest);
        CloseHandle(file);return ok;
    }
    BY_HANDLE_FILE_INFORMATION info;
    union {USN_RECORD record;BYTE buffer[4096];} data;
    DWORD got=0;
    BOOL versioned=GetFileInformationByHandle(file,&info)&&
        DeviceIoControl(file,FSCTL_READ_FILE_USN_DATA,NULL,0,&data,sizeof(data),&got,NULL)&&
        got>=FIELD_OFFSET(USN_RECORD,FileName)&&data.record.MajorVersion==2&&data.record.Usn>0;
    if(versioned){
        for(unsigned i=0;i<ARRAYSIZE(drawingDigests);++i){
            const DrawingDigest* entry=&drawingDigests[i];
            if(entry->usn==data.record.Usn&&entry->volume==info.dwVolumeSerialNumber&&
               entry->indexHigh==info.nFileIndexHigh&&entry->indexLow==info.nFileIndexLow&&
               entry->sizeHigh==info.nFileSizeHigh&&entry->sizeLow==info.nFileSizeLow&&
               !CompareFileTime(&entry->writeTime,&info.ftLastWriteTime)){
                memcpy(digest,entry->digest,32);CloseHandle(file);return TRUE;
            }
        }
    }
    BOOL ok=digest_handle(file,digest);
    if(ok&&versioned){
        DrawingDigest* entry=&drawingDigests[nextDigest++%ARRAYSIZE(drawingDigests)];
        *entry=(DrawingDigest){info.dwVolumeSerialNumber,info.nFileIndexHigh,info.nFileIndexLow,
            info.nFileSizeHigh,info.nFileSizeLow,info.ftLastWriteTime,data.record.Usn,{0}};
        memcpy(entry->digest,digest,32);
    }
    CloseHandle(file);return ok;
}
static void append_file(const wchar_t* path){
    Frame* f=&current;if(!f->valid)return;
    if(f->count>=MaxFrameInputs){f->valid=FALSE;return;}
    Dependency* d=f->deps+f->count++;
    wcscpy(d->path,path);f->valid=playback_digest(path,d->id)&&add(&f->key,d->id,32);
}
typedef struct OpenCel {void* doc;struct OpenCel* next;} OpenCel;
static __thread OpenCel* cel_list;
static __thread void* rendered_doc;
EXPORT void __cdecl TrackCel(void* doc){
    OpenCel* n=malloc(sizeof(*n));if(n){n->doc=doc;n->next=cel_list;cel_list=n;}
}
EXPORT void __cdecl UntrackCel(void* doc){
    OpenCel** pp=&cel_list;while(*pp){if((*pp)->doc==doc){OpenCel* e=*pp;*pp=e->next;free(e);return;}pp=&(*pp)->next;}
}
static BOOL open_drawing_changed(void){
    typedef int(THIS *Modified)(void*);
    for(OpenCel* n=cel_list;n;n=n->next){
        void *doc=n->doc;
        if(doc && PTR(doc,0)==(void*)0x9d85f4 && ((Modified)(*(void***)doc)[14])(doc))return TRUE;
    }
    return FALSE;
}
static void* dirty_cel(const wchar_t* path,void* except){
    wchar_t name[MAX_PATH];typedef int(THIS *Modified)(void*);
    for(OpenCel* n=cel_list;n;n=n->next){
        void* doc=n->doc;
        if(doc==except||PTR(doc,0)!=(void*)0x9d85f4)continue;
        if(native_path((char*)doc+16,name)&&!_wcsicmp(name,path)&&((Modified)(*(void***)doc)[14])(doc))return doc;
    }
    return NULL;
}
EXPORT void* __cdecl RenderCel(void* temporary,void* args){
    typedef void*(THIS *Render)(void*,void*);
    wchar_t path[MAX_PATH];void* live=NULL;
    if(native_path((char*)temporary+16,path))live=dirty_cel(path,temporary);
    void* source=live?live:temporary;
    if(live){current.live=TRUE;trace("unsaved",current.frame,0);}
    void* pixels=((Render)0x440a10)(source,args);
    if(current.probing&&current.capture>=0){
        current.valid=current.valid&&live&&snapshot_live_paint(&current,(unsigned)current.capture,source,pixels);
        current.capture=-1;
    }
    rendered_doc=source;return pixels;
}
EXPORT void* __cdecl CelGeometry(void){return (char*)rendered_doc+0x80;}
EXPORT int __cdecl DependencyPath(void* frame){
    if(!current.probing)return 0;
    MEMORY_BASIC_INFORMATION site,ours;if(!VirtualQuery(PTR(frame,4),&site,sizeof(site))||!VirtualQuery((void*)DependencyPath,&ours,sizeof(ours))||site.AllocationBase!=ours.AllocationBase)return 0;
    Frame* f=&current;wchar_t path[MAX_PATH];if(f->capture>=0)f->valid=FALSE;f->capture=-1;
    if(!native_path((char*)frame-0x74,path)||f->nsources>=MaxFrameInputs){f->valid=FALSE;return 1;}
    unsigned n=f->nsources++;MotionSource* src=&f->sources[n];wcscpy(src->path,path);src->paint=NULL;
    if(dirty_cel(path,NULL)){
        f->live=TRUE;f->capture=(int)n;
        return 0; // This single cel goes through RenderCel on its owning thread.
    }
    if(GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES){--f->nsources;f->missing=TRUE;return 1;}
    append_file(path);
    if(f->valid)f->valid=motion_source_key(path,f->deps[f->count-1].id,src->id);
    return 1;
}
EXPORT void __cdecl MissingSource(void){if(current.probing)current.missing=TRUE;}
static BOOL unchanged(void){
    BYTE h[32];for(unsigned n=0;n<current.count;n++)
        if(!file_digest(current.deps[n].path,h)||memcmp(h,current.deps[n].id,32))return FALSE;
    return TRUE;
}

// Stylos ships this cdecl zlib ABI. Wine's cabinet.dll exports compression stubs.
typedef int (__cdecl *ZlibExpand)(BYTE*,DWORD*,const BYTE*,DWORD);
static FARPROC host_zlib(const char* name){
    HMODULE zlib=GetModuleHandleW(L"zlib.dll");
    return zlib?GetProcAddress(zlib,name):NULL;
}
#include "display_bitmap.h"
static BOOL getall(HANDLE f,void* p,DWORD n){DWORD r=0;return ReadFile(f,p,n,&r,0)&&r==n;}
static __thread BOOL log_size;
static BOOL display_pixels(void* bp,void* bitmap,const BYTE* data,int width,int height){
    Frame* f=&current;if(log_size){trace("display-size",f->w,f->h);trace("source-size",f->fullw,f->fullh);log_size=FALSE;}
    HWND window=PTR(PTR(bp,-0x1c),8);
    if(wine_runtime() && width==f->w && height==f->h){
        // Wine's device bitmap upload avoids dirty-page tracking on a large DIB section.
        typedef void(THIS *Attach)(void*,HBITMAP,int);
        static Attach attach;
        if(!attach)attach=(Attach)GetProcAddress(GetModuleHandleW(L"rcwCmn.dll"),"?Attach@RCBitmap@@QAEXPAUHBITMAP__@@H@Z");
        HDC screen=GetDC(window);
        HBITMAP surface=screen && attach?CreateCompatibleBitmap(screen,width,height):NULL;
        BITMAP device;
        BOOL uploaded=surface && GetObjectW(surface,sizeof device,&device)==sizeof device &&
            device.bmPlanes==1 && device.bmBitsPixel==32 &&
            blit_pixels(screen,surface,width,height,data,width,height);
        if(screen)ReleaseDC(window,screen);
        if(uploaded){attach(bitmap,surface,1);return TRUE;} // RCBitmap takes ownership.
        if(surface)DeleteObject(surface);
    }
    CALLPTR(0x9d011c,BmpCreate)(bitmap,window,f->w,f->h,32,1,0);
    HBITMAP bm=PTR(bitmap,0x10);
    HDC dc=GetDC(window);
    BOOL ok=blit_pixels(dc,bm,f->w,f->h,data,width,height);
    if(dc)ReleaseDC(window,dc);if(!ok&&bm)CALLPTR(0x9cfa00,DestroyBitmap)(bitmap);
    return ok;
}
static BOOL load_frame(void* bp,void* bitmap,const WCHAR* path,int width,int height){
    DWORD size=(DWORD)width*height*4;
    HANDLE fd=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,0,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,0);
    if(fd==INVALID_HANDLE_VALUE)return FALSE;
    Header h;LARGE_INTEGER fileSize;BYTE *blob=0,*pixels=0;BOOL ok=FALSE;DECOMPRESSOR_HANDLE z=0;
    if(!GetFileSizeEx(fd,&fileSize)||!getall(fd,&h,sizeof(h))||h.w!=(DWORD)width||h.h!=(DWORD)height||!h.size||fileSize.QuadPart!=sizeof(h)+h.size)goto done;
    if(h.magic==FrameLz4){
        if(!playback_block_size(size,h.size))goto done;
    }else if(h.magic==FrameZlib){
        if(h.size>size+(size>>12)+(size>>14)+(size>>25)+13)goto done;
    }else if(h.magic!=FrameXpress||h.size>size+65536)goto done;
    blob=malloc(h.size);pixels=malloc(size);if(!blob||!pixels||!getall(fd,blob,h.size))goto done;
    if(h.magic==FrameLz4){
        if(!decode_playback_block(&h,blob,pixels,size))goto done;
    }else if(h.magic==FrameZlib){
        ZlibExpand expand=(ZlibExpand)host_zlib("uncompress");
        DWORD length=size;
        if(!expand||expand(pixels,&length,blob,h.size)!=0||length!=size)goto done;
    }else{
        SIZE_T length;
        if(wine_runtime()||!CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF,0,&z)
           ||!Decompress(z,blob,h.size,pixels,size,&length)||length!=size)goto done;
    }
    BYTE sum[32];if(h.magic!=FrameLz4 && (!sha(pixels,size,sum)||memcmp(sum,h.digest,32)))goto done;
    ok=display_pixels(bp,bitmap,pixels,width,height);
done:
    if(z)CloseDecompressor(z);free(blob);free(pixels);CloseHandle(fd);return ok;
}
static __thread void* live_slots[128];
static __thread unsigned live_count;
static __thread void* slot_base;
static __thread ULONGLONG deviceBudget;

// Stylos assigns one bitmap slot to each distinct exposure for a modal playback.
struct PlaybackMatch {
    void *doc,*slots;
    int slot, frame, width, height, fullWidth, fullHeight;
    int background,bank,darken,shadow,all;
    LONG generation,sceneRevision;
};
typedef struct {
    struct PlaybackMatch match;
    WCHAR path[MAX_PATH];
    int width,height;
} PlaybackSlot;
static __thread PlaybackSlot prepared[256];
static void remember_frame(PlaybackSlot *slot,const struct PlaybackMatch *match,
                           const WCHAR *path,int width,int height){
    if(current.dirtySheet || current.live || current.missing)return;
    slot->match=*match;wcscpy(slot->path,path);slot->width=width;slot->height=height;
}
EXPORT void __cdecl NewPlayback(void){
    live_count=0;log_size=TRUE;memset(prepared,0,sizeof prepared);
    measurePlayback=GetEnvironmentVariableW(L"STYLOS_RENDER_TRACE",NULL,0)>0;
    RenderSettings config=render_settings();
    MEMORYSTATUSEX memory={sizeof memory};
    deviceBudget=64ull<<20;
    if(GlobalMemoryStatusEx(&memory)){
        ULONGLONG configured=(ULONGLONG)config.memory_mib<<20;
        ULONGLONG room=memory.ullAvailVirtual>(384ull<<20)?memory.ullAvailVirtual-(384ull<<20):0;
        deviceBudget=max(deviceBudget,min(room,min(configured,memory.ullAvailPhys/4)));
    }
}
static void track_slot(void* bp,void* bitmap,int w,int h){
    if(slot_base!=PTR(bp,-0x78)){slot_base=PTR(bp,-0x78);live_count=0;}
    if(!PTR(bitmap,0x10))return;
    ULONGLONG bytes=(ULONGLONG)w*h*4,budget=64ull<<20;
    DIBSECTION section;
    if(wine_runtime() && GetObjectW(PTR(bitmap,0x10),sizeof section,&section)==sizeof(BITMAP)){
        MEMORYSTATUSEX memory={sizeof memory};
        if(GlobalMemoryStatusEx(&memory)){
            if(memory.ullAvailVirtual<(256ull<<20) || memory.ullAvailPhys<(512ull<<20)){
                unsigned keep=max(live_count,2u);
                if(memory.ullAvailVirtual<(96ull<<20) || memory.ullAvailPhys<(128ull<<20))keep=max(2u,keep/2);
                deviceBudget=min(deviceBudget,bytes*keep);
            }
            budget=max(budget,deviceBudget);
        }
    }
    unsigned limit=(unsigned)min(128ull,max(2ull,budget/bytes));
    for(unsigned i=0;i<live_count;i++)if(live_slots[i]==bitmap)return;
    // Playback scans cyclically. Keep the already prepared prefix and rotate
    // the overflow slot; FIFO would discard every exposure on every lap.
    while(live_count>=limit){
        trace("evict",current.frame,(int)live_count);
        CALLPTR(0x9cfa00,DestroyBitmap)(live_slots[--live_count]);
    }
    live_slots[live_count++]=bitmap;
}
#include "live_request.h"
static void queue_bitmap(const WCHAR* path,void* bitmap);
static BOOL scaled_frame_path(const WCHAR* dir,const BYTE content[32],const Frame* f,WCHAR path[MAX_PATH]){
    if(f->live||(f->fullw==f->w&&f->fullh==f->h))return FALSE;
    WCHAR name[72];return display_frame_name(content,f->w,f->h,name)&&swprintf(path,MAX_PATH,L"%ls\\%ls",dir,name)>=0;
}
static int begin_frame(void* bp,void* bitmap){
    Frame* f=&current;f->probing=FALSE;f->valid=FALSE;f->missing=FALSE;f->file[0]=0;f->count=f->nsources=0;f->capture=-1;f->live=FALSE;memset(f->context,0,sizeof(f->context));f->snapshot=InterlockedIncrement(&serialNumber);int frame=V(bp,-0x14);
    int slot=(int)(((intptr_t)bitmap-(intptr_t)PTR(bp,-0x78))/40);
    void* doc=PTR(bp,8);
    wchar_t path[MAX_PATH],dir[MAX_PATH];f->dirtySheet=V(doc,0x20)>0;if(!native_path((char*)doc+16,path)||!isext(path,L".sxf")||!cache_dir(dir))return 0;
    f->w=V(bp,-0x2c);f->h=V(bp,-0x28);f->frame=frame;
    f->fullw=V(bp,-0x50);f->fullh=V(bp,-0x4c);f->all=V(bp,-0xa8);
    if(f->fullw<1||f->fullh<1||f->fullw>20000||f->fullh>20000||(uint64_t)f->fullw*f->fullh>64*1024*1024)return 0;
    if(f->w<=0||f->h<=0||(uint64_t)f->w*f->h>64*1024*1024)return 0;
    struct PlaybackMatch match={doc,PTR(bp,-0x78),slot,frame,f->w,f->h,f->fullw,f->fullh,
        V(bp,-0xe0),*(WORD*)((char*)bp-0xa0),V(bp,-0xc4),V(bp,-0xd8),f->all,
        InterlockedCompareExchange(&contentRevision,0,0),InterlockedCompareExchange(&revision,0,0)};
    PlaybackSlot *saved=&prepared[(unsigned)slot%ARRAYSIZE(prepared)];
    if(!f->dirtySheet && saved->path[0] && !memcmp(&saved->match,&match,sizeof match) && !open_drawing_changed() &&
       load_frame(bp,bitmap,saved->path,saved->width,saved->height)){
        track_slot(bp,bitmap,f->w,f->h);trace("playback-hit",frame,slot);return 1;
    }
    saved->path[0]=0;
    if(!hash_init(&f->key))return 0;
    f->valid=TRUE;
    append_file(path);
    // Include the saved scene description and image-affecting drawing preferences.
    // The legacy native key includes the sheet; the content key below uses the live placements.
    add(&f->key,path,(DWORD)(wcslen(path)*sizeof(wchar_t)));
    wchar_t sceneInfo[MAX_PATH];wcscpy(sceneInfo,path);wcscpy(wcsrchr(sceneInfo,L'.'),L".mn6");
    if(GetFileAttributesW(sceneInfo)!=INVALID_FILE_ATTRIBUTES){append_file(sceneInfo);if(f->valid)memcpy(f->context[0],f->deps[f->count-1].id,32);}
    wchar_t appdata[MAX_PATH],pref[MAX_PATH];
    DWORD appn=GetEnvironmentVariableW(L"APPDATA",appdata,MAX_PATH);
    if(appn && appn<MAX_PATH){
        const wchar_t* names[]={L"AppColor",L"AppVecSetting"};
        for(int i=0;i<2;i++){
            if(swprintf(pref,MAX_PATH,L"%ls\\CELSYS\\RETAS STUDIO\\Stylos\\2.0\\Preference\\Data\\%ls\\pref.pff",appdata,names[i])>0 && GetFileAttributesW(pref)!=INVALID_FILE_ATTRIBUTES){append_file(pref);if(f->valid)memcpy(f->context[i+1],f->deps[f->count-1].id,32);}
        }
    }
    // The settings object has one alignment gap after the 16-bit layer selector.
    add(&f->key,(char*)bp-0x100+8,0x2a);add(&f->key,(char*)bp-0x100+0x34,0x20);
    const int args[]={(unsigned short)V(bp,-0xa0),V(bp,-0xc4),V(bp,-0xd8),V(bp,-0xa8),V(bp,-0x50),V(bp,-0x4c),f->w,f->h,4};
    add(&f->key,args,sizeof(args));
    // Let the native exposure resolver enumerate layers, holds and filenames in paint order.
    // Only modified, open drawings need native pixels during this pass.
    f->probing=TRUE;
    void* obj=((Probe)0x4f5bf0)(doc,args[0],frame,args[1],args[2],args[3],1,1,0);
    f->probing=FALSE;
    if(obj)((Dispose)(*(void***)obj)[0])(obj,1);else f->valid=FALSE;
    BYTE key[32];if(!finish(&f->key,key)||!f->valid||f->capture>=0)return 0;
    wchar_t hex[65];for(int i=0;i<32;i++)swprintf(hex+i*2,3,L"%02x",key[i]);
    if(swprintf(f->file,MAX_PATH,L"%ls\\%ls.frm",dir,hex)<0){f->valid=FALSE;return 0;}
    BYTE prefs[32],ids[MaxFrameInputs][32],content[32];WCHAR name[72],fullPath[MAX_PATH],scaledPath[MAX_PATH];
    for(unsigned i=0;i<f->nsources;++i)memcpy(ids[i],f->sources[i].id,32);
    if(worker_settings_key(100,(DWORD)V(bp,-0xe0),*(WORD*)((char*)bp-0xa0),V(bp,-0xc4),V(bp,-0xd8),f->all,
                           f->fullw,f->fullh,prefs)&&exposure_key(prefs,f->context,ids,f->nsources,f->missing,f->fullw,f->fullh,content)){
        worker_frame_name(content,name);
        BOOL scaled=scaled_frame_path(dir,content,f,scaledPath);
        if(scaled&&load_frame(bp,bitmap,scaledPath,f->w,f->h)){
            remember_frame(saved,&match,scaledPath,f->w,f->h);
            track_slot(bp,bitmap,f->w,f->h);trace("display-hit",frame,slot);return 1;
        }
        BOOL hit=!f->live&&swprintf(fullPath,MAX_PATH,L"%ls\\%ls",dir,name)>=0&&load_frame(bp,bitmap,fullPath,f->fullw,f->fullh);
        if(hit||live_frame(bp,bitmap)){
            if(scaled)queue_bitmap(scaledPath,bitmap);
            if(hit)remember_frame(saved,&match,fullPath,f->fullw,f->fullh);
            track_slot(bp,bitmap,f->w,f->h);trace(hit?"content-hit":"ipc-hit",frame,slot);return 1;
        }
    }
    if(!f->dirtySheet&&!f->live&&!f->missing&&load_frame(bp,bitmap,f->file,f->w,f->h)){
        track_slot(bp,bitmap,f->w,f->h);trace("hit",frame,slot);return 1;
    }
    trace("miss",frame,slot);return 0;
}
EXPORT int __cdecl BeginFrame(void* bp,void* bitmap){
    attach_progress();int result=begin_frame(bp,bitmap);
    for(unsigned i=0;i<current.nsources;++i)if(current.sources[i].paint){CloseHandle(current.sources[i].paint);current.sources[i].paint=NULL;}
    return result;
}
typedef struct {wchar_t path[MAX_PATH];int w,h,frame;DWORD size;BYTE* pixels;} WriteTask;
static volatile LONG queued;
static void publish(const WriteTask* task){
    Header h={FrameLz4,task->w,task->h,0,{0}};
    wchar_t root[MAX_PATH];ULARGE_INTEGER freeBytes;
    if(!cache_dir(root)||_wcsnicmp(root,task->path,wcslen(root))||task->path[wcslen(root)]!=L'\\'||!GetDiskFreeSpaceExW(root,&freeBytes,0,0)||freeBytes.QuadPart<128ULL*1024*1024+task->size)return;
    int capacity=LZ4_compressBound((int)task->size);
    BYTE *packed=capacity?malloc(capacity):NULL;
    if(packed && encode_playback_block(&h,task->pixels,task->size,packed,capacity) &&
       store_cache_file(root,task->path,&h,sizeof(h),packed,h.size,render_settings().disk_mib))
        trace("stored",task->frame,(int)h.size);
    free(packed);
}
static VOID CALLBACK write_later(PTP_CALLBACK_INSTANCE ctx,void* ptr){
    WriteTask* task=ptr;publish(task);free(task->pixels);free(task);InterlockedDecrement(&queued);
}
static void queue_bitmap(const WCHAR* path,void* bitmap){
    Frame* f=&current;
    if(InterlockedIncrement(&queued)>2){InterlockedDecrement(&queued);return;}
    WriteTask* task=NULL;BITMAP bm;HBITMAP handle=PTR(bitmap,0x10);
    if(!handle||!GetObjectW(handle,sizeof(bm),&bm)||bm.bmWidth!=f->w||bm.bmHeight!=f->h)goto done;
    task=calloc(1,sizeof(*task));if(!task)goto done;
    task->w=f->w;task->h=f->h;task->frame=f->frame;task->size=(DWORD)f->w*f->h*4;
    wcscpy(task->path,path);task->pixels=malloc(task->size);if(!task->pixels)goto done;
    BITMAPINFO bi;bitmap_info(&bi,f->w,f->h);
    HDC dc=GetDC(NULL);int rows=GetDIBits(dc,handle,0,f->h,task->pixels,&bi,DIB_RGB_COLORS);ReleaseDC(NULL,dc);
    if(rows==f->h){
        if(TrySubmitThreadpoolCallback(write_later,task,NULL))return;
    }
done:
    if(task){free(task->pixels);free(task);}InterlockedDecrement(&queued);
}
EXPORT void __cdecl StoreFrame(void* bp,void* bitmap){
    Frame* f=&current;if(!f->valid||f->missing||f->live||f->dirtySheet||!f->file[0]||!unchanged())return;
    track_slot(bp,bitmap,f->w,f->h);
    queue_bitmap(f->file,bitmap);f->valid=FALSE;
}
typedef void (__cdecl *Raster)(const RECT*,BYTE*,const BYTE*,int,int,DWORD);
#define FAST_RASTER ((Raster)0x9cee80)
typedef struct { RECT rect;BYTE* dst;const BYTE* src;int ds,ss;DWORD color;HANDLE done; } Strip;
static VOID CALLBACK render_strip(PTP_CALLBACK_INSTANCE context,void* arg){
    Strip* s=arg;FAST_RASTER(&s->rect,s->dst,s->src,s->ds,s->ss,s->color);
    SetEventWhenCallbackReturns(context,s->done);
}
EXPORT void __cdecl ParallelRaster(const RECT* r,BYTE* dst,const BYTE* src,int ds,int ss,DWORD color){
    int h=r->bottom-r->top,w=r->right-r->left;
    if(h<16||w<=0||(int64_t)w*h<65536||ds<w*4||ss<w||((uintptr_t)dst<(uintptr_t)src+(size_t)ss*(h-1)+w && (uintptr_t)src<(uintptr_t)dst+(size_t)ds*(h-1)+4u*w)){
        FAST_RASTER(r,dst,src,ds,ss,color);return;
    }
    int half=h/2;
    Strip child={{0,0,w,h-half},dst+(size_t)ds*half,src+(size_t)ss*half,ds,ss,color,NULL};
    child.done=CreateEventW(NULL,FALSE,FALSE,NULL);
    if(!child.done||!TrySubmitThreadpoolCallback(render_strip,&child,NULL)){
        if(child.done)CloseHandle(child.done);FAST_RASTER(r,dst,src,ds,ss,color);return;
    }
    RECT first={0,0,w,half};FAST_RASTER(&first,dst,src,ds,ss,color);
    WaitForSingleObject(child.done,INFINITE);CloseHandle(child.done);
    static LONG counted;if(InterlockedCompareExchange(&counted,1,0)==0)trace("parallel-mask",w,h);
}
