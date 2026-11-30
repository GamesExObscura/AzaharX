// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>

namespace gamepad::link_buttons {
enum Extra : unsigned { Guide=16, Touchpad, Misc, Paddle1, Paddle2, Paddle3, Paddle4, End };
constexpr unsigned DigitalHome=End;
constexpr std::uint32_t Bit(unsigned button) { return std::uint32_t{1}<<button; }

// The LAN bridge reuses the report size, but owns this optional tail extension.
inline void Write(std::uint8_t* report,std::uint32_t buttons) {
    report[124]='C'; report[125]='P'; report[126]=1;
    report[127]=static_cast<std::uint8_t>(buttons>>Guide);
}
inline std::uint32_t Read(const std::uint8_t* report) {
    if (report[124]!='C' || report[125]!='P' || report[126]!=1) return 0;
    return std::uint32_t{report[127]}<<Guide;
}
}
