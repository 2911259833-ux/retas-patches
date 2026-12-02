#pragma once
static BOOL request_live_pixels(void* bp,HANDLE* mapping,BYTE** view){
    Frame* f=&current;BOOL ok=FALSE;HANDLE surface=NULL;BYTE* pixels=NULL;
    AcquireSRWLockExclusive(&serviceLock);
    // Foreground owns the same renderer as the idle scheduler. Preempt only
    // unfinished background work; completed immutable cache entries survive.
    HostService* s=&hostService;
    if(s->bg&&WaitForSingleObject(s->done,0)!=WAIT_OBJECT_0)stop_service();
    else if(s->bg){
        completedBg=s->bg;completedBgResult=finish_saved(s);
    }
    if(!connect_service(NULL))goto done;
    DWORD size=(DWORD)f->fullw*f->fullh*4;WCHAR name[100];
    surface_name(name,GetCurrentProcessId(),s->session,f->snapshot);
    surface=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,size,name);
    if(!surface)goto done;
    pixels=MapViewOfFile(surface,FILE_MAP_READ,0,0,size);if(!pixels)goto done;
    MotionRequest* r=s->r;r->width=f->fullw;r->height=f->fullh;r->background=V(bp,-0xe0);
    r->bank=*(WORD*)((char*)bp-0xa0);r->darken=V(bp,-0xc4);r->shadow=V(bp,-0xd8);r->show_all=f->all;
    r->missing=f->missing;r->snapshot=f->snapshot;r->count=f->nsources;memcpy(r->context,f->context,96);
    for(unsigned i=0;i<f->nsources;++i){
        wcscpy(r->sources[i],f->sources[i].path);memcpy(r->digests[i],f->sources[i].id,32);r->dirty[i]=f->sources[i].paint!=NULL;
    }
    if(!submit_request(MotionLive,NULL))goto done;
    report_progress(NoticeLive,f->frame+1,0,f->nsources,0);
    if(IsWindow(progressLabel)){paint_progress(progressLabel,0,0,0);UpdateWindow(progressLabel);}
    HANDLE events[]={s->done,s->process};
    // Leave all document commands queued while the native playback stack is live.
    DWORD wait;ULONGLONG start=GetTickCount64();
    while((wait=WaitForMultipleObjects(2,events,FALSE,100))==WAIT_TIMEOUT&&GetTickCount64()-start<30000){
        report_progress(NoticeLive,f->frame+1,r->cel_hits+r->cel_renders+r->paints,f->nsources,0);
        if(IsWindow(progressLabel)){paint_progress(progressLabel,0,0,0);UpdateWindow(progressLabel);}
    }
    if(wait==WAIT_OBJECT_0){
        if(r->success){report_progress(NoticeLiveDone,f->frame+1,0,0,0);trace("ipc-cel-hits",f->frame,r->cel_hits);trace("ipc-live-paints",f->frame,r->paints);ok=TRUE;*mapping=surface;*view=pixels;surface=NULL;pixels=NULL;}
    }else stop_service();
done:
    if(pixels)UnmapViewOfFile(pixels);if(surface)CloseHandle(surface);
    InterlockedExchange(&lastForegroundTick,(LONG)GetTickCount());
    ReleaseSRWLockExclusive(&serviceLock);return ok;
}

static BOOL live_frame(void* bp,void* bitmap){
    HANDLE map=NULL;BYTE* data=NULL;
    if(!request_live_pixels(bp,&map,&data))return FALSE;
    BOOL ok=display_pixels(bp,bitmap,data,current.fullw,current.fullh);
    UnmapViewOfFile(data);CloseHandle(map);return ok;
}
