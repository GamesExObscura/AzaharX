// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace DoubleShot {
using Clock = std::chrono::steady_clock;
constexpr unsigned Width = 320, Height = 240;
using Pixel = std::uint32_t;
using Picture = std::vector<Pixel>;
using Stereo = std::array<std::int16_t, 2>;
inline std::atomic_bool Connected{};
inline std::atomic_bool MediaActive{};
// Private sessions may load the native HOME applet on demand after a grid boot.
inline std::atomic_bool NativeHomeAvailable{}, CloseSoftwareToGrid{};
inline std::atomic_uint Generation{};
inline std::mutex FrameMutex, InputMutex, AudioMutex;
inline std::shared_ptr<Picture> CurrentFrame;
inline std::deque<Stereo> Audio;
inline Clock::time_point InputTime{};
struct InputState {
    unsigned buttons{};
    std::array<float, 4> axes{};
    std::array<float, 3> accel{}, gyro{};
    bool touch{};
    float x{}, y{};
    bool has_motion = true;
};
inline InputState Controls;
constexpr unsigned HomeMask = 0x10000, RightStickMask = 0x20000, LeftStickMask = 0x40000;
constexpr unsigned ExtraMask(unsigned bit) { return 1u << (18 + bit); }
struct RemapCapture {
    std::uint64_t id{};
    unsigned previous{};
    std::array<bool, 2> armed{};
    std::optional<unsigned> pending;
    bool analog{};
};
inline RemapCapture Capture;
inline std::uint64_t NextCapture{};
inline float StickMagnitude(const InputState& state, unsigned stick) {
    return std::max(std::abs(state.axes[stick * 2]), std::abs(state.axes[stick * 2 + 1]));
}
inline std::uint64_t StartRemap(bool analog) {
    std::lock_guard lock(InputMutex);
    const bool current = Connected && Clock::now() - InputTime <= std::chrono::milliseconds(120);
    Capture = {++NextCapture, current ? Controls.buttons : 0,
               {!current || StickMagnitude(Controls, 0) < 0.25f,
                !current || StickMagnitude(Controls, 1) < 0.25f}, {}, analog};
    return Capture.id;
}
inline void StopRemap(std::uint64_t id) {
    std::lock_guard lock(InputMutex);
    if (Capture.id == id) Capture = {};
}
inline std::optional<unsigned> TakeRemap(std::uint64_t id) {
    std::lock_guard lock(InputMutex);
    if (!Connected || Capture.id != id) return {};
    return std::exchange(Capture.pending, {});
}
inline unsigned U16(std::span<const std::uint8_t> raw, unsigned n) {
    return unsigned(raw[n]) | (unsigned(raw[n + 1]) << 8);
}
inline void PutInput(std::span<const std::uint8_t> raw) {
    if (raw.size() != 128) return;
    InputState next{};
    next.buttons = (unsigned(raw[2]) << 8) | raw[3];
    if (raw[80] & 0x80) next.buttons |= LeftStickMask;
    if (raw[80] & 0x40) next.buttons |= RightStickMask;
    if (raw[124]=='C' && raw[125]=='P' && raw[126]==1) {
        if (raw[127]&0x81) next.buttons |= HomeMask;
        next.buttons |= unsigned(raw[127]&0x7e) << 18;
    }
    for (unsigned i = 0; i < next.axes.size(); ++i)
        next.axes[i] = std::clamp((int(U16(raw, 6 + 2*i)) - 2048)/1536.0f, -1.0f, 1.0f);
    for (unsigned i = 0; i < 3; ++i) {
        const auto a = U16(raw, 15 + 2*i);
        const auto g = U16(raw, 21 + 3*i) | (unsigned(raw[23 + 3*i]) << 16);
        next.accel[i] = (int(a ^ 0x8000) - 0x8000)/1024.0f;
        next.gyro[i] = (int(g ^ 0x800000) - 0x800000)*(57.2957795f/4096.0f);
    }
    next.touch = (raw[37] & 0x40) != 0;
    // LAN motion/state metadata precedes the existing figure and button tails.
    if (raw[116]=='D' && raw[117]=='S' && raw[118]==1)
        next.has_motion = (raw[119]&1)!=0;
    next.x = std::clamp((int(U16(raw, 36) & 0xfff) - 92)/3883.0f, 0.0f, 319.0f/320);
    next.y = std::clamp((3841 - int(U16(raw, 38) & 0xfff))/3440.0f, 0.0f, 239.0f/240);
    std::lock_guard lock(InputMutex);
    if (Capture.id && !Capture.pending) {
        if (!Capture.analog) {
            const auto pressed = next.buttons & ~Capture.previous;
            if (std::has_single_bit(pressed)) Capture.pending = pressed;
            Capture.previous = next.buttons;
        } else {
            for (unsigned i = 0; i < Capture.armed.size(); ++i) {
                const auto offset = StickMagnitude(next, i);
                if (offset < 0.25f) Capture.armed[i] = true;
                else if (offset > 0.65f && Capture.armed[i]) {
                    Capture.pending = i;
                    break;
                }
            }
        }
    }
    Controls = next;
    InputTime = Clock::now();
}
inline bool ReadInput(InputState& out) {
    if (!Connected) return false;
    std::lock_guard lock(InputMutex);
    if (Clock::now() - InputTime > std::chrono::milliseconds(120)) return false;
    out = Controls;
    return true;
}
inline void PutAudio(std::span<const Stereo> frames) {
    if (!Connected) return;
    std::unique_lock lock(AudioMutex, std::try_to_lock);
    if (!lock) return;
    for (const auto& frame : frames) {
        if (Audio.size() == 2048) Audio.pop_front();
        Audio.push_back(frame);
    }
}
inline void Reset() {
    Connected = false;
    ++Generation;
    std::scoped_lock lock(FrameMutex, InputMutex, AudioMutex);
    CurrentFrame.reset();
    InputTime = {};
    Capture = {};
    Audio.clear();
}
inline void SetMediaActive(bool active) {
    MediaActive = active;
    ++Generation;
    std::scoped_lock lock(FrameMutex, AudioMutex);
    CurrentFrame.reset();
    Audio.clear();
}
}
