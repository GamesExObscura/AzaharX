// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "InputReport.h"
#include <chrono>
#include <mutex>

namespace gamepad {
enum class Feature : std::uint32_t {
    Input = 1, Video = 2, Speakers = 4, Microphone = 8, Camera = 16,
    NfcRead = 32, NfcWrite = 64, SensorBar = 128, IrRemote = 256, Rumble = 512
};
constexpr std::uint32_t AllFeatures = 1023;
enum class State { Idle, Connecting, Connected, Releasing, Fault };

struct Snapshot {
    State state{State::Idle};
    std::uint64_t generation{};
    std::uint32_t capabilities{};
    std::optional<InputReport> input;
};

// No device/USB/radio implementation yet. A future backend must acknowledge
// ownership and release; local timeout alone must never claim radio teardown.
class Session {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto InputTimeout = std::chrono::microseconds(16667);
    std::optional<std::uint64_t> Begin();
    bool BackendReady(std::uint64_t generation, std::uint32_t capabilities);
    bool AcceptInput(std::uint64_t generation, std::span<const std::uint8_t> bytes,
                     Clock::time_point now);
    Snapshot Read(Clock::time_point now, Clock::duration timeout=InputTimeout) const;
    void RequestDisconnect();
    bool BackendReleased(std::uint64_t generation);
    void BackendFailed(std::uint64_t generation);
    bool MayUse(Feature feature, bool guest_requested, bool user_allowed) const;
private:
    mutable std::mutex mutex_;
    State state_{State::Idle};
    std::uint64_t generation_{};
    std::uint32_t capabilities_{};
    std::optional<InputReport> input_;
    Clock::time_point last_input_{};
};
} // namespace gamepad
