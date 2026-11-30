// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <span>

namespace gamepad::link_amiibo {
// Toy Pad command layout: Ellerbach/LegoDimensions, LegoDimensionsProtocol.md.
// Snapshot order is native pad 1 (center), 2 (left), 3 (right).
class DimensionsLights {
    using Color=std::array<std::uint8_t,3>;
    struct Region {
        Color from{},to{};
        std::uint64_t at{};
        unsigned mode{},on{},off{},count{};
        bool known{};
        Color At(std::uint64_t now) const {
            const auto elapsed=now>at?now-at:0;
            if (mode==1) {
                const auto period=std::max(1u,on+off);
                const auto cycle=elapsed/period;
                if (count!=255 && cycle>=count) return {};
                return elapsed%period<on?to:Color{};
            }
            if (mode==2 && on && count) {
                const auto step=elapsed/on;
                if (count!=255 && step>=count) return count%2?to:from;
                const auto phase=elapsed%on;
                Color result{};
                for (unsigned i=0;i<3;++i) {
                    const auto start=step%2?to[i]:from[i], end=step%2?from[i]:to[i];
                    result[i]=static_cast<std::uint8_t>((start*(on-phase)+end*phase)/on);
                }
                return result;
            }
            return mode==2?from:to;
        }
    };
    std::mutex mutex_;
    std::array<Region,3> pads_{};
public:
    void Reset() { std::lock_guard lock(mutex_); pads_={}; }
    void Apply(std::span<const std::uint8_t,32> data,std::uint64_t now) {
        const auto command=data[2];
        if (command==0xc1 || data[0]!=0x55) return;
        unsigned length{};
        switch (command) {
        case 0xc0: length=6; break;
        case 0xc2: length=8; break;
        case 0xc3: length=9; break;
        case 0xc4: length=5; break;
        case 0xc6: length=20; break;
        case 0xc7: length=23; break;
        case 0xc8: length=14; break;
        default: return;
        }
        if (data[1]!=length) return;
        std::lock_guard lock(mutex_);
        const auto set=[&](unsigned i,unsigned mode,unsigned on,unsigned off,unsigned count,Color color) {
            const auto from=pads_[i].At(now);
            pads_[i]={from,color,now,mode,on,off,count,true};
        };
        if (command==0xc6 || command==0xc7 || command==0xc8) {
            const unsigned stride=command==0xc6?6:command==0xc7?7:4;
            for (unsigned i=0;i<3;++i) {
                const auto p=4+i*stride;
                if (!data[p]) continue;
                if (command==0xc8) set(i,0,0,0,0,{data[p+1],data[p+2],data[p+3]});
                else if (command==0xc6) set(i,2,std::max(1u,unsigned(data[p+1]))*40,0,data[p+2],{data[p+3],data[p+4],data[p+5]});
                else set(i,1,unsigned(data[p+1])*40,unsigned(data[p+2])*40,data[p+3],{data[p+4],data[p+5],data[p+6]});
            }
        } else {
            const unsigned pad=data[4];
            if (pad>3) return;
            for (unsigned i=0;i<3;++i) if (!pad || pad==i+1) {
                if (command==0xc0) set(i,0,0,0,0,{data[5],data[6],data[7]});
                else if (command==0xc2) set(i,2,std::max(1u,unsigned(data[5]))*40,0,data[6],{data[7],data[8],data[9]});
                else if (command==0xc3) set(i,1,unsigned(data[5])*40,unsigned(data[6])*40,data[7],{data[8],data[9],data[10]});
                // Random fades are decorative; choose a deterministic target without consuming game RNG.
                else set(i,2,std::max(1u,unsigned(data[5]))*40,0,data[6],
                    {static_cast<std::uint8_t>(now+i*97),static_cast<std::uint8_t>((now>>3)+i*53),static_cast<std::uint8_t>((now>>6)+i*19)});
            }
        }
    }
    std::array<std::uint8_t,10> Snapshot(std::uint64_t now) {
        std::lock_guard lock(mutex_);
        std::array<std::uint8_t,10> out{};
        for (unsigned i=0;i<3;++i) if (pads_[i].known) {
            out[0]|=1u<<i;
            const auto color=pads_[i].At(now);
            std::ranges::copy(color,out.begin()+1+i*3);
        }
        return out;
    }
};
inline DimensionsLights PortalLights;
inline bool VerifyDimensionsLights() {
    DimensionsLights lights;
    std::array<std::uint8_t,32> command{0x55,6,0xc0,1,0,0,128,0};
    lights.Apply(command,1000);
    const auto green=lights.Snapshot(1000);
    if (green[0]!=7 || green[2]!=128 || green[5]!=128 || green[8]!=128) return false;
    command={0x55,8,0xc2,2,2,1,1,255,0,0};
    lights.Apply(command,1000);
    const auto half=lights.Snapshot(1020), faded=lights.Snapshot(1040);
    if (half[4]!=127 || half[5]!=64 || faded[4]!=255 || faded[5]) return false;
    command={0x55,9,0xc3,3,3,1,1,255,0,0,192};
    lights.Apply(command,1100);
    if (lights.Snapshot(1100)[9]!=192 || lights.Snapshot(1140)[9] || lights.Snapshot(1180)[9]!=192) return false;
    command={0x55,14,0xc8,4,1,255,255,0,0,0,0,0,1,255,255,255};
    lights.Apply(command,1200);
    const auto mixed=lights.Snapshot(1200);
    if (mixed[1]!=255 || mixed[2]!=255 || mixed[3] || mixed[4]!=255 || mixed[7]!=255 || mixed[9]!=255) return false;
    command={0x55,20,0xc6,5,1,1,1,0,0,255,0,0,0,0,0,0,1,1,2,255,0,0};
    lights.Apply(command,1300);
    if (lights.Snapshot(1340)[3]!=255 || lights.Snapshot(1340)[4]!=255 || lights.Snapshot(1380)[8]!=255) return false;
    command={0x55,3,0xc1,6,2};
    const auto before=lights.Snapshot(1400);
    lights.Apply(command,1400);
    if (lights.Snapshot(1400)!=before) return false;
    command={0x55,6,0xc0,7,4,255,0,0};
    lights.Apply(command,1400);
    if (lights.Snapshot(1400)!=before) return false;
    lights.Reset();
    return lights.Snapshot(1400)==std::array<std::uint8_t,10>{};
}
}
