// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
namespace doubleshot::device {
// Automatic launches must also exit if the emulator closes before any game starts.
// Stop Game may replace the Cemu process; retain a bounded handoff grace.
class PhysicalHostLifetime {
public:
    static constexpr std::uint64_t GraceMs=8000;
    void Own(){owned_=true;}
    bool Close(bool anyLive,std::uint64_t now){
        if(anyLive){seen_=true;missing_=false;return false;}
        if(!seen_&&!owned_)return false;
        if(!missing_){missing_=true;since_=now;return false;}
        return now>=since_&&now-since_>=GraceMs;
    }
private:
    bool seen_{},missing_{},owned_{};std::uint64_t since_{};
};
}
