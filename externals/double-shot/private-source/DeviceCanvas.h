// SPDX-License-Identifier: MIT
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <span>
#include <cstdint>
namespace doubleshot::device {
// GDI draws directly into the bytes published to the bridge. No GetDIBits
// readback or temporary full-frame copy on each physical GamePad refresh.
struct DeviceCanvas {
    HDC dc{};HBITMAP bitmap{};HGDIOBJ old{};std::uint32_t* pixels{};
    ~DeviceCanvas(){if(dc){if(old)SelectObject(dc,old);DeleteDC(dc);}if(bitmap)DeleteObject(bitmap);}
    bool Prepare(){
        if(dc&&bitmap&&pixels)return true;
        BITMAPINFO info{};info.bmiHeader={sizeof(BITMAPINFOHEADER),864,-480,1,32,BI_RGB};
        dc=CreateCompatibleDC(nullptr);
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&pixels),nullptr,0);
        if(!dc||!bitmap){if(dc)DeleteDC(dc);if(bitmap)DeleteObject(bitmap);dc=nullptr;bitmap=nullptr;pixels=nullptr;return false;}
        old=SelectObject(dc,bitmap);return true;
    }
    std::span<const std::uint32_t> Pixels()const{return {pixels,864u*480u};}
};
}
