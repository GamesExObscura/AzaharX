// SPDX-License-Identifier: MPL-2.0
// Wire offsets reviewed against Mema Hacking's BSD-2-Clause libdrc and docs.
// See THIRD-PARTY-NOTICES.txt for attribution and pinned reference revision.
#include "InputReport.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace gamepad {
namespace {
std::int32_t SignedLittle(const std::uint8_t* p, unsigned count) {
    std::uint32_t value=0;
    for (unsigned i=0;i<count;++i) value|=std::uint32_t{p[i]}<<(8*i);
    const auto sign=std::uint32_t{1}<<(count*8-1);
    return static_cast<std::int32_t>(value & (sign-1)) - static_cast<std::int32_t>(value & sign);
}
}
std::optional<InputReport> DecodeInput(std::span<const std::uint8_t> bytes) {
    if (bytes.size() != InputReportSize) return std::nullopt;
    InputReport result;
    std::copy(bytes.begin(), bytes.end(), result.raw.begin());
    result.sequence_bytes = {bytes[0], bytes[1]};
    result.buttons = static_cast<std::uint16_t>((unsigned{bytes[2]} << 8) | bytes[3]);
    result.power = bytes[4]; result.battery = bytes[5]; result.volume = bytes[14];
    for (std::size_t i = 0; i < result.sticks.size(); ++i)
        result.sticks[i] = static_cast<std::uint16_t>(bytes[6 + i * 2] | (unsigned{bytes[7 + i * 2]} << 8));
    // UIC command 07 documents little-endian signed 16-/24-bit sensor samples.
    std::copy_n(bytes.begin() + 15, result.raw_motion.size(), result.raw_motion.begin());
    for (unsigned i=0;i<3;++i) {
        result.accelerometer[i]=SignedLittle(bytes.data()+15+2*i,2);
        result.gyroscope[i]=SignedLittle(bytes.data()+21+3*i,3);
    }
    for (std::size_t i = 0; i < result.touch_x.size(); ++i) {
        const auto offset = 36 + 4 * i;
        result.touch_x[i] = static_cast<std::uint16_t>(bytes[offset] | ((bytes[offset + 1] & 15u) << 8));
        result.touch_y[i] = static_cast<std::uint16_t>(bytes[offset + 2] | ((bytes[offset + 3] & 15u) << 8));
    }
    for (unsigned i = 0; i < 4; ++i)
        result.pressure |= static_cast<std::uint16_t>(((bytes[37 + i * 2] >> 4) & 7u) << (3 * i));
    result.microphone_status = bytes[79];
    result.extra_buttons = bytes[80] & 0xf0;
    result.nfc_status = bytes[80] & 0x0f;
    result.infrared_status = bytes[81];
    return result;
}
std::optional<CalibratedMotion> NormalizeMotion(const InputReport& input, const MotionCalibration& c) {
    CalibratedMotion result;
    for (unsigned i=0;i<3;++i) {
        if (!std::isfinite(c.accel_zero[i]) || !std::isfinite(c.gyro_zero[i]) ||
            !std::isfinite(c.accel_counts_per_g[i]) || c.accel_counts_per_g[i]<=0 ||
            !std::isfinite(c.gyro_counts_per_radian_second[i]) || c.gyro_counts_per_radian_second[i]<=0) return std::nullopt;
        result.acceleration_g[i]=(input.accelerometer[i]-c.accel_zero[i])/c.accel_counts_per_g[i];
        result.angular_velocity[i]=(input.gyroscope[i]-c.gyro_zero[i])/c.gyro_counts_per_radian_second[i];
        if (!std::isfinite(result.acceleration_g[i]) || !std::isfinite(result.angular_velocity[i])) return std::nullopt;
    }
    return result;
}

std::optional<double> NormalizeAxis(std::uint16_t value, AxisCalibration c) {
    if (!(c.minimum < c.center && c.center < c.maximum) ||
        !std::isfinite(c.deadzone) || c.deadzone < 0 || c.deadzone >= 1) return std::nullopt;
    const double delta = static_cast<double>(std::clamp(value, c.minimum, c.maximum)) - c.center;
    const double range = delta < 0 ? c.center - c.minimum : c.maximum - c.center;
    const double result = delta / range;
    return std::abs(result) < c.deadzone ? 0.0 : result;
}

std::optional<std::array<double, 2>> NormalizeTouch(const InputReport& report, TouchCalibration c) {
    if (c.raw_x1 == c.raw_x2 || c.raw_y1 == c.raw_y2 ||
        std::max({c.raw_x1, c.raw_x2, c.raw_y1, c.raw_y2}) > 4095 ||
        !std::isfinite(c.x1) || !std::isfinite(c.y1) || !std::isfinite(c.x2) || !std::isfinite(c.y2) ||
        c.x1 < 0 || c.y1 < 0 || c.x2 < 0 || c.y2 < 0 ||
        c.x1 > 1 || c.y1 > 1 || c.x2 > 1 || c.y2 > 1 || c.x1 == c.x2 || c.y1 == c.y2)
        return std::nullopt;
    const auto sum_x = std::accumulate(report.touch_x.begin(), report.touch_x.end(), 0u);
    const auto sum_y = std::accumulate(report.touch_y.begin(), report.touch_y.end(), 0u);
    const auto x = c.x1 + (static_cast<double>(sum_x / 10) - c.raw_x1) * (c.x2 - c.x1) / (static_cast<double>(c.raw_x2) - c.raw_x1);
    const auto y = c.y1 + (static_cast<double>(sum_y / 10) - c.raw_y1) * (c.y2 - c.y1) / (static_cast<double>(c.raw_y2) - c.raw_y1);
    return std::array{std::clamp(x, 0.0, 1.0), std::clamp(y, 0.0, 1.0)};
}
} // namespace gamepad
