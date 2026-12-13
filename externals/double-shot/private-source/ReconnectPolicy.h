// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace doubleshot::device {
class ReconnectPolicy {
public:
    void Arm(std::wstring identity,std::uint64_t now){identity_=std::move(identity);next_=now;attempts_=0;}
    void Cancel(){identity_.clear();next_=0;attempts_=0;}
    bool Matches(std::wstring_view identity)const{return !identity_.empty()&&identity==identity_;}
    const std::wstring& Identity()const{return identity_;}
    bool Due(std::uint64_t now)const{return !identity_.empty()&&now>=next_;}
    void Retry(std::uint64_t now){next_=now+(500'000ull<<std::min(attempts_++,3u));}
    void Healthy(std::uint64_t now){attempts_=0;next_=now;}
private:
    std::wstring identity_;
    std::uint64_t next_{};
    unsigned attempts_{};
};
}
