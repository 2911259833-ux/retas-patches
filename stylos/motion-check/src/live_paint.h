#pragma once
typedef int (THIS *MotionIntMethod)(void*);
typedef void (THIS *MotionLockMethod)(void*,int,int,int);
typedef void (THIS *MotionMoveMethod)(void*,int,int);
typedef void (THIS *MotionVoidMethod)(void*);
typedef DWORD (THIS *MotionReadColor)(void*);

// Called on the Stylos document's owner thread. GetColor is the same virtual
// used by the native score compositor and returns packed R,G,B,A bytes.
static BOOL snapshot_live_paint(Frame* f,unsigned i,void* doc,void* pixels){
    HMODULE common=GetModuleHandleW(L"rcwCmn.dll");
    MotionIntMethod width=(MotionIntMethod)GetProcAddress(common,"?GetWidth@RCVOffscreen@@QBEHXZ");
    MotionIntMethod height=(MotionIntMethod)GetProcAddress(common,"?GetHeight@RCVOffscreen@@QBEHXZ");
    MotionLockMethod lock=(MotionLockMethod)GetProcAddress(common,"?Lock@RCVOffscreen@@QAEXHHH@Z");
    MotionVoidMethod unlock=(MotionVoidMethod)GetProcAddress(common,"?Unlock@RCVOffscreen@@QAEXXZ");
    MotionMoveMethod move=(MotionMoveMethod)GetProcAddress(common,"?MoveCursor@RCVOffscreen@@QAEXHH@Z");
    typedef int (THIS *HasBlock)(void*,int,int);
    HasBlock present=(HasBlock)GetProcAddress(common,"?IsCreatedBlockByIndex@RCVOffscreen@@QAEHHH@Z");
    if(!pixels||!width||!height||!lock||!unlock||!move)return FALSE;
    int w=width(pixels),h=height(pixels);if(w<1||h<1)return FALSE;
    RECT crop={0,0,w,h};
    if(!f->all){
        typedef void*(THIS *FrameRect)(void*,void*);
        RECT native;((FrameRect)0x4f90d0)((char*)doc+0x80,&native);crop=native;
        CALLPTR(0x9d00bc,MotionVoidMethod)(&native);
    }
    DWORD size=(DWORD)f->fullw*f->fullh*4;WCHAR name[100];
    dirty_name(name,GetCurrentProcessId(),f->snapshot,i);
    HANDLE map=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,size,name);
    if(!map)return FALSE;
    DWORD* dest=MapViewOfFile(map,FILE_MAP_ALL_ACCESS,0,0,size);BOOL ok=FALSE;
    if(dest){
        MotionReadColor color=(MotionReadColor)(*(void***)pixels)[0x68/4];
        int left=max(0,crop.left),top=max(0,crop.top);
        int right=(int)min((int64_t)w,min((int64_t)crop.right,(int64_t)crop.left+f->fullw));
        int bottom=(int)min((int64_t)h,min((int64_t)crop.bottom,(int64_t)crop.top+f->fullh));
        lock(pixels,0,0,0);
        for(int ty=top/256;ty*256<bottom;++ty)for(int tx=left/256;tx*256<right;++tx){
            if(present&&!present(pixels,tx,ty))continue;
            for(int y=max(top,ty*256);y<min(bottom,(ty+1)*256);++y)for(int x=max(left,tx*256);x<min(right,(tx+1)*256);++x){
            move(pixels,x,y);DWORD rgba=color(pixels);
            if(rgba>>24)dest[(size_t)(y-crop.top)*f->fullw+(x-crop.left)]=rgba;
        }
        }
        unlock(pixels);
        BYTE raw[32];ok=sha(dest,size,raw)&&motion_source_key(L".live",raw,f->sources[i].id);
        UnmapViewOfFile(dest);
    }
    if(ok){f->sources[i].paint=map;trace("live-paint",f->frame,i);}else CloseHandle(map);
    return ok;
}
