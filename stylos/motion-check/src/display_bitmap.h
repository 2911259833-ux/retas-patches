#pragma once
#include <windows.h>
#include <string.h>
static void bitmap_info(BITMAPINFO* bi,int w,int h){
    memset(bi,0,sizeof(*bi));bi->bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi->bmiHeader.biWidth=w;
    bi->bmiHeader.biHeight=-h;bi->bmiHeader.biPlanes=1;bi->bmiHeader.biBitCount=32;
}
static BOOL blit_pixels(HDC dc,HBITMAP bm,int dw,int dh,const BYTE* data,int width,int height){
    BOOL ok=FALSE;
    BITMAPINFO info;bitmap_info(&info,width,height);
    if(bm&&dc){
        if(width==dw&&height==dh)ok=SetDIBits(dc,bm,0,height,data,&info,DIB_RGB_COLORS)==height;
        else{
            HDC mem=CreateCompatibleDC(dc);if(mem){HGDIOBJ old=SelectObject(mem,bm);
                SetStretchBltMode(mem,HALFTONE);SetBrushOrgEx(mem,0,0,NULL);
                int rows=StretchDIBits(mem,0,0,dw,dh,0,0,width,height,data,&info,DIB_RGB_COLORS,SRCCOPY);
                ok=rows>0;SelectObject(mem,old);DeleteDC(mem);}
        }
    }
    return ok;
}
