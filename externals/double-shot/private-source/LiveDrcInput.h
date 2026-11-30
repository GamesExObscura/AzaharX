// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <array>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <span>

namespace gamepad::live_input {
struct Sample {
    std::uint64_t generation{}, sequence{};
    std::uint32_t hold{}, pressed{}, released{};
    std::uint32_t link_buttons{};
    std::array<float,4> sticks{};
    std::array<float,3> acceleration{}, gyro{};
    std::array<float,2> touch{};
    bool valid{}, touching{};
};

// Private, in-memory simulated backend. No OS input injection or device access.
void Open(bool remote=false);
void Close();
bool Begin(std::uint32_t token);
bool Report(std::uint64_t elapsed_us, bool hold_for_disconnect);
bool RemoteReport(std::span<const std::uint8_t>);
void Disconnect();
bool Release();
std::optional<Sample> Read();
std::optional<Sample> ReadRemote();
bool RemoteAttached();
void SetRemoteRumble(bool on);
bool Motor(const std::uint8_t* pattern, unsigned bits);
bool MotorOn();
void Save(std::ostream&);
}
