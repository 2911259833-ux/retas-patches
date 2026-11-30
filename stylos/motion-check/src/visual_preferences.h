#pragma once
// MotionCheckDlg/pref.pff stores big-endian length-prefixed name/value pairs.
// Only the five fields below affect canonical 100% composition.
static BOOL visual_preferences(const WCHAR* path,DWORD values[5]){
    static const char* keys[]={"BGColor","ShowScoreLayer","Darken","ShowShadowLayer","ShowAll"};
    DWORD defaults[]={0xffffff,2,0,0,0};memcpy(values,defaults,sizeof(defaults));
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,0,NULL);
    if(f==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND||GetLastError()==ERROR_PATH_NOT_FOUND;
    DWORD size=GetFileSize(f,NULL),got=0;BYTE* data=size<=1024*1024?malloc(size?size:1):NULL;
    BOOL ok=data&&ReadFile(f,data,size,&got,NULL)&&got==size;CloseHandle(f);
    unsigned seen=0;
    for(DWORD pos=0;ok&&pos<size;){
        if(size-pos<2){ok=FALSE;break;}DWORD n=(data[pos]<<8)|data[pos+1];pos+=2;
        if(n>size-pos||size-pos-n<2){ok=FALSE;break;}
        const BYTE* label=data+pos;pos+=n;
        DWORD width=(data[pos]<<8)|data[pos+1];pos+=2;if(width>size-pos){ok=FALSE;break;}
        for(unsigned j=0;j<5;++j)if(!(seen&(1u<<j))&&strlen(keys[j])==n&&!memcmp(label,keys[j],n)){
            seen|=1u<<j;
            if(width==(j==1?2u:4u)){DWORD value=0;for(DWORD k=0;k<width;++k)value=(value<<8)|data[pos+k];values[j]=j>=2?(value!=0):value;}
        }
        pos+=width;
    }
    free(data);return ok;
}
