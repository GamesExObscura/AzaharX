// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>
#include <numbers>
#include <span>

namespace doubleshot::device {
struct PhysicalMotion {
    std::array<double,3> accel{}, gyro{};
    static PhysicalMotion Decode(std::span<const std::uint8_t,128> raw) {
        const auto signedLE=[&](unsigned at,unsigned size) {
            unsigned value=0;for(unsigned i=0;i<size;++i)value|=unsigned(raw[at+i])<<(8*i);
            const unsigned sign=1u<<(8*size-1);
            return int(value&(sign-1))-int(value&sign);
        };
        // Inverse of Vanilla's SDL -> physical GamePad packet encoder:
        // lib/gamepad/input.c (InputPacketAccelerometer / InputPacketGyroscope)
        // and gui/ui/ui_sdl.c (SDL_CONTROLLERSENSORUPDATE).
        // Packet accel order is Z,-X,-Y; gyro order is Z,X,Y in SDL space.
        // DoubleShot's existing canonical wire space is accel -X,Y,Z; gyro X,-Y,-Z.
        constexpr double g=8000.0;
        constexpr double rate=(1200.0/154000.0)*(std::numbers::pi/180.0);
        return {{signedLE(17,2)/g,-signedLE(19,2)/g,signedLE(15,2)/g},
                {signedLE(24,3)*rate,-signedLE(27,3)*rate,-signedLE(21,3)*rate}};
    }
};
}
