// SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <span>
#include <cstdint>
namespace doubleshot::camera_check {
// Draw the complete preview offscreen and publish it with one blit. Retaining a
// stale image must remain visible as recovery, never count as a live frame.
class PreviewSurface {
public:
    ~PreviewSurface(){Reset();}
    PreviewSurface()=default;
    PreviewSurface(const PreviewSurface&)=delete;
    PreviewSurface& operator=(const PreviewSurface&)=delete;
    bool Paint(HDC target,int width,int height,std::span<const std::uint32_t> pixels,
               unsigned sourceWidth,unsigned sourceHeight,bool recovering){
        if(width<=0||height<=0)return true;
        if(!dc_||width_!=width||height_!=height){
            Reset();dc_=CreateCompatibleDC(target);
            if(!dc_)return false;
            bitmap_=CreateCompatibleBitmap(target,width,height);
            if(!bitmap_){Reset();return false;}
            original_=SelectObject(dc_,bitmap_);width_=width;height_=height;
        }
        RECT area{0,0,width,height};
        if(pixels.size()==std::size_t(sourceWidth)*sourceHeight&&!pixels.empty()){
            BITMAPINFO b{};b.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
            b.bmiHeader.biWidth=LONG(sourceWidth);b.bmiHeader.biHeight=-LONG(sourceHeight);
            b.bmiHeader.biPlanes=1;b.bmiHeader.biBitCount=32;b.bmiHeader.biCompression=BI_RGB;
            SetStretchBltMode(dc_,COLORONCOLOR);
            if(StretchDIBits(dc_,0,0,width,height,0,0,sourceWidth,sourceHeight,
                             pixels.data(),&b,DIB_RGB_COLORS,SRCCOPY)==GDI_ERROR)return false;
        }else{
            FillRect(dc_,&area,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            SetTextColor(dc_,RGB(255,255,255));SetBkMode(dc_,TRANSPARENT);
            DrawTextW(dc_,L"Waiting for a decoded physical GamePad camera image...",-1,
                      &area,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        }
        if(recovering&&!pixels.empty()){
            RECT banner{0,0,width,28};FillRect(dc_,&banner,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            SetTextColor(dc_,RGB(255,220,100));SetBkMode(dc_,TRANSPARENT);
            DrawTextW(dc_,L"Recovering camera — last image retained",-1,&banner,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        }
        return BitBlt(target,0,0,width,height,dc_,0,0,SRCCOPY)!=FALSE;
    }
private:
    void Reset(){
        if(dc_&&original_)SelectObject(dc_,original_);
        if(bitmap_)DeleteObject(bitmap_);if(dc_)DeleteDC(dc_);
        dc_=nullptr;bitmap_=nullptr;original_=nullptr;width_=height_=0;
    }
    HDC dc_{};HBITMAP bitmap_{};HGDIOBJ original_{};int width_{},height_{};
};
struct PreviewContinuity {
    std::uint64_t lastFrame{};bool recovering{};unsigned recoveries{};
    bool Frame(std::uint64_t now){lastFrame=now;const bool changed=recovering;recovering=false;return changed;}
    bool Tick(std::uint64_t now){
        if(lastFrame&&now>=lastFrame&&now-lastFrame>750'000&&!recovering){recovering=true;++recoveries;return true;}
        return false;
    }
};
}
