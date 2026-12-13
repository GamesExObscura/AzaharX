// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
namespace doubleshot::capture {
// Hosts renew requests every 200 ms. A stalled or disconnected host cannot
// leave either physical device recording indefinitely.
struct Demand {
    static constexpr std::uint64_t Lease=600'000;
    std::uint64_t mic_at{},camera_at{},mic_until{},camera_until{};
    void Microphone(bool wanted,std::uint64_t now){mic_at=now;mic_until=wanted?now+Lease:0;}
    void Camera(bool wanted,std::uint64_t now){camera_at=now;camera_until=wanted?now+Lease:0;}
    unsigned Mask(std::uint64_t now,bool active,unsigned available)const{
        if(!active)return 0;
        return available&((mic_until&&now>=mic_at&&now<mic_until?1u:0u)|
            (camera_until&&now>=camera_at&&now<camera_until?2u:0u));
    }
};
}
