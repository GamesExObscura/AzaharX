// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace doubleshot::device {
// Only a firmware-feedback timeout authorizes a normal USB reset. An ordinary
// process/encoder/port error must continue through the existing reopen path.
inline constexpr int C5FeedbackTimeoutExit=40;
inline constexpr int C5ResetAttemptedExit=41;
inline constexpr int C5ResetFailedExit=42;
inline constexpr std::uint64_t C5FeedbackTimeoutUs=10'000'000;

class C5Recovery {
public:
    bool Allowed(std::uint64_t now)const {
        if(!attempts_)return true;
        return now>=next_&&(attempts_<3||now-window_>=300'000'000);
    }
    void Attempted(std::uint64_t now){
        if(!attempts_||now-window_>=300'000'000){window_=now;attempts_=0;}
        ++attempts_;next_=now+30'000'000;healthySince_=0;
    }
    void Observe(bool firmwareAlive,std::uint64_t now){
        if(!firmwareAlive){healthySince_=0;return;}
        if(!healthySince_)healthySince_=now;
        if(now-healthySince_>=30'000'000){attempts_=0;next_=window_=0;}
    }
    void Clear(){*this={};}
private:
    std::uint64_t next_{},window_{},healthySince_{};
    unsigned attempts_{};
};
}
