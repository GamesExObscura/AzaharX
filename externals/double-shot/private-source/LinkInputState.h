// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace gamepad::link_state {
constexpr std::size_t Offset=116;
inline bool Present(std::span<const std::uint8_t> report) {
    return report.size()==128 && report[Offset]=='D' && report[Offset+1]=='S' && report[Offset+2]==1;
}
inline bool Motion(std::span<const std::uint8_t> report) {
    return Present(report) && (report[Offset+3]&1);
}
inline bool StreamState(std::span<const std::uint8_t> report) {
    return Present(report) && (report[Offset+3]&2);
}
inline void Write(std::uint8_t* report,bool motion) {
    report[Offset]='D';report[Offset+1]='S';report[Offset+2]=1;report[Offset+3]=2|(motion?1:0);
}
}
