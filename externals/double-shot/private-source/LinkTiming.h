// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace gamepad::ally {
class PingHistory {
public:
    void Sent(std::uint64_t stamp) { outstanding_[next_]=stamp; next_=(next_+1)%outstanding_.size(); }
    std::optional<std::uint64_t> Received(std::uint64_t stamp,std::uint64_t now) {
        if (!stamp || now<stamp) return {};
        for (auto& slot:outstanding_) if (slot==stamp) { slot=0; return now-stamp; }
        return {};
    }
private:
    std::array<std::uint64_t,8> outstanding_{};
    std::size_t next_{};
};

constexpr bool MediaQueueRoom(std::size_t bytes,std::size_t packets,std::uint64_t oldest_age) {
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    return bytes<256*1024 && packets<12 && oldest_age<45000;
#else
    return bytes<256*1024 && packets<24 && oldest_age<90000;
#endif
}
constexpr bool WriteStalled(std::uint64_t now,std::uint64_t progress) {
    return now>=progress && now-progress>=1000000;
}
}
