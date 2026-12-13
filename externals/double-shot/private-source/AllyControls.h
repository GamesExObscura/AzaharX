// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "LinkButtons.h"
#include <xinput.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace gamepad::ally::controls {
constexpr std::array SourceNames{L"A",L"B",L"X",L"Y",L"LB",L"RB",L"LT",L"RT",L"Menu",L"View",
    L"D-pad Up",L"D-pad Down",L"D-pad Left",L"D-pad Right",L"Left Stick",L"Right Stick"};
constexpr std::array TargetNames{L"A",L"B",L"X",L"Y",L"L",L"R",L"ZL",L"ZR",L"+",L"-",
    L"D-pad Up",L"D-pad Down",L"D-pad Left",L"D-pad Right",L"L Stick Click",L"R Stick Click"};
// Cemu receives a virtual physical device, whose game actions remain remappable in Input Settings.
constexpr std::array CemuTargetNames{L"South (default B)",L"East (default A)",L"West (default Y)",L"North (default X)",
    L"L1",L"R1",L"L2",L"R2",L"Start / +",L"Back / -",L"D-pad Up",L"D-pad Down",
    L"D-pad Left",L"D-pad Right",L"L Stick Click",L"R Stick Click"};
constexpr std::array<unsigned,16> TargetBits{0x8000,0x4000,0x2000,0x1000,0x20,0x10,0x80,0x40,8,4,
    0x0200,0x0100,0x0800,0x0400,0x00040000,0x00020000};
using Bindings=std::array<unsigned,16>;
constexpr Bindings Default{0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
constexpr Bindings RawDefault{1,2,0,3,4,5,6,7,9,8,24,25,26,27,10,11};
inline std::wstring SourceName(unsigned id,bool raw) {
    if (!raw && id<SourceNames.size()) return SourceNames[id];
    if (id>=24 && id<=27) return SourceNames[10+id-24];
    return L"Button "+std::to_wstring(id+1);
}
constexpr std::array ExtraNames{L"Guide / PS",L"Touchpad click",L"Capture / Share (extra)",
    L"Paddle 1",L"Paddle 2",L"Paddle 3",L"Paddle 4"};
constexpr std::uint32_t Physical(const XINPUT_GAMEPAD& p) {
    constexpr std::array<unsigned,16> keys{XINPUT_GAMEPAD_A,XINPUT_GAMEPAD_B,XINPUT_GAMEPAD_X,XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER,XINPUT_GAMEPAD_RIGHT_SHOULDER,0,0,XINPUT_GAMEPAD_START,XINPUT_GAMEPAD_BACK,
        XINPUT_GAMEPAD_DPAD_UP,XINPUT_GAMEPAD_DPAD_DOWN,XINPUT_GAMEPAD_DPAD_LEFT,XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_LEFT_THUMB,XINPUT_GAMEPAD_RIGHT_THUMB};
    std::uint32_t mask=0;
    for (unsigned i=0;i<keys.size();++i) if (p.wButtons&keys[i]) mask|=1u<<i;
    if (p.bLeftTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD) mask|=1u<<6;
    if (p.bRightTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD) mask|=1u<<7;
    return mask;
}
constexpr unsigned Map(std::uint32_t mask,const Bindings& binding) {
    unsigned out=0;
    for (unsigned i=0;i<binding.size();++i) if (mask&(1u<<binding[i])) out|=TargetBits[i];
    return out;
}
constexpr bool Valid(const Bindings& binding,unsigned count=16) {
    unsigned used=0;
    for (auto b:binding) {
        if (b>=32 || b>=count || (used&(1u<<b))) return false;
        used|=1u<<b;
    }
    return true;
}
constexpr void Assign(Bindings& binding,unsigned target,unsigned source,unsigned count=16) {
    if (target>=binding.size() || source>=count || source>=32) return;
    const auto old=std::find(binding.begin(),binding.end(),source);
    if (old!=binding.end()) std::swap(*old,binding[target]);
    else binding[target]=source;
}
constexpr std::uint32_t Pressed(std::uint32_t previous,std::uint32_t current) {
    return current&~previous;
}
struct Touch { unsigned x,y; };
constexpr std::optional<Touch> TouchAt(long x,long y,long width,long height,bool clamp) {
    if (width<=0 || height<=0 || (!clamp && (x<0 || y<0 || x>=width || y>=height))) return {};
    return Touch{static_cast<unsigned>(92+3883*std::clamp(x,0L,width)/width),
        static_cast<unsigned>(3841-3440*std::clamp(y,0L,height)/height)};
}
struct Motion {
    std::array<double,3> accel{0,0,1}, gyro{};
};
inline void PackMotion(std::uint8_t* data,const Motion& s) {
    const auto counts=[](double value,double scale,double limit) {
        return std::isfinite(value)?static_cast<std::int32_t>(std::lround(std::clamp(value*scale,-limit,limit))):0;
    };
    for (unsigned i=0;i<3;++i) {
        const auto a=static_cast<std::uint32_t>(counts(s.accel[i],1024,32767));
        const auto g=static_cast<std::uint32_t>(counts(s.gyro[i],4096,8388607));
        for (unsigned j=0;j<2;++j) data[15+2*i+j]=static_cast<std::uint8_t>(a>>(8*j));
        for (unsigned j=0;j<3;++j) data[21+3*i+j]=static_cast<std::uint8_t>(g>>(8*j));
    }
}
}
