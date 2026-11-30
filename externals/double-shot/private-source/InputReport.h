// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace gamepad {
inline constexpr std::size_t InputReportSize = 128;

struct InputReport {
    std::array<std::uint8_t, InputReportSize> raw{};
    std::array<std::uint8_t, 2> sequence_bytes{};
    std::uint16_t buttons{};
    std::uint8_t extra_buttons{}, nfc_status{}, power{}, battery{}, volume{};
    std::array<std::uint16_t, 4> sticks{};
    std::array<std::uint8_t, 21> raw_motion{};
    std::array<std::int32_t, 3> accelerometer{}; // X, Y, Z signed 16-bit counts.
    std::array<std::int32_t, 3> gyroscope{}; // Roll, yaw, pitch signed 24-bit counts.
    std::array<std::uint16_t, 10> touch_x{}, touch_y{};
    std::uint16_t pressure{};
    std::uint8_t microphone_status{}, infrared_status{};
    bool TouchPressed() const { return pressure != 0; }
};

// Parsing is framing only, NOT authentication or proof that a pad is connected.
std::optional<InputReport> DecodeInput(std::span<const std::uint8_t> bytes);
struct MotionCalibration {
    std::array<double,3> accel_zero{}, accel_counts_per_g{};
    std::array<double,3> gyro_zero{}, gyro_counts_per_radian_second{};
};
struct CalibratedMotion { std::array<double,3> acceleration_g{}, angular_velocity{}; };
// Requires real per-pad calibration; no fabricated sensor scale/orientation.
std::optional<CalibratedMotion> NormalizeMotion(const InputReport&, const MotionCalibration&);

struct AxisCalibration {
    std::uint16_t minimum{}, center{}, maximum{};
    double deadzone{};
};
std::optional<double> NormalizeAxis(std::uint16_t value, AxisCalibration calibration);

struct TouchCalibration {
    std::uint16_t raw_x1{}, raw_y1{}, raw_x2{}, raw_y2{};
    double x1{}, y1{}, x2{}, y2{};
};
std::optional<std::array<double, 2>> NormalizeTouch(const InputReport& report,
                                                  TouchCalibration calibration);
} // namespace gamepad
