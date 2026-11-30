// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>

namespace gamepad::ally::controls {
constexpr unsigned MotorStrength(unsigned normal, unsigned maximum, unsigned percent) {
    percent = std::min(percent, 100u);
    return percent <= 50 ? normal * percent / 50 :
        normal + (maximum - normal) * (percent - 50) / 50;
}
}
