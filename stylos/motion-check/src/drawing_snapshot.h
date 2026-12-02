#pragma once
/* Wine volumes commonly lack an NTFS journal. Keep exact source bytes so a
   held drawing can reuse its SHA-256 even when timestamps can be restored.
   Read into private memory; release the file handle normally after each use. */
typedef struct {
    WCHAR path[MAX_PATH];
    BYTE *bytes,digest[32];
    DWORD size;
    ULONGLONG used;
} SourceSnapshot;
static __thread SourceSnapshot snapshots[96];
static __thread BYTE *scratch;
static __thread DWORD scratchCap,retained;
static __thread ULONGLONG useCount;
static void discard_snapshot(SourceSnapshot *s){
    retained-=s->size;free(s->bytes);memset(s,0,sizeof *s);
}
static BOOL snapshot_digest(HANDLE file,const WCHAR *path,BYTE digest[32]){
    enum { PerFile=16*1024*1024, Budget=64*1024*1024 };
    LARGE_INTEGER size;
    if(!GetFileSizeEx(file,&size) || size.QuadPart<=0 || size.QuadPart>PerFile)return FALSE;
    DWORD n=size.LowPart,got=0;
    if(n>scratchCap){
        BYTE *b=realloc(scratch,n);
        if(!b)return FALSE;
        scratch=b;scratchCap=n;
    }
    if(!ReadFile(file,scratch,n,&got,NULL) || got!=n)return FALSE;
    BYTE extra;LARGE_INTEGER after;
    if(!ReadFile(file,&extra,1,&got,NULL) || got || !GetFileSizeEx(file,&after) || after.QuadPart!=size.QuadPart)return FALSE;
    SourceSnapshot *slot=NULL;
    for(unsigned i=0;i<ARRAYSIZE(snapshots);++i){
        SourceSnapshot *e=snapshots+i;
        if(!e->bytes){if(!slot)slot=e;continue;}
        if(_wcsicmp(e->path,path))continue;
        if(e->size==n && !memcmp(e->bytes,scratch,n)){
            memcpy(digest,e->digest,32);e->used=++useCount;return TRUE;
        }
        discard_snapshot(e);slot=e;break;
    }
    if(!sha(scratch,n,digest))return FALSE;
    while(!slot || retained+n>Budget){
        SourceSnapshot *old=NULL;
        for(unsigned i=0;i<ARRAYSIZE(snapshots);++i)
            if(snapshots[i].bytes && (!old || snapshots[i].used<old->used))old=snapshots+i;
        if(!old)return TRUE;
        discard_snapshot(old);if(!slot)slot=old;
    }
    BYTE *saved=malloc(n);
    if(saved){
        memcpy(saved,scratch,n);slot->bytes=saved;slot->size=n;retained+=n;
        wcscpy(slot->path,path);memcpy(slot->digest,digest,32);slot->used=++useCount;
    }
    return TRUE;
}
