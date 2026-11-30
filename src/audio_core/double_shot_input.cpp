// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <array>
#include <bit>
#include "LinkMic.h"
#include "audio_core/double_shot_input.h"
#include "audio_core/input_details.h"
#include "common/double_shot.h"

namespace AudioCore {
void DoubleShotInput::StartSampling(const InputParameters& params) {
    parameters = params;
    sampling = params.sample_rate >= 8000 && params.sample_rate <= 48000 &&
               (params.sample_size == 8 || params.sample_size == 16);
    initialized = false;
    phase = 0;
    ++gamepad::link_mic::GuestInit;
}

void DoubleShotInput::StopSampling() {
    sampling = initialized = false;
    phase = 0;
}

bool DoubleShotInput::IsSampling() {
    return sampling;
}

void DoubleShotInput::AdjustSampleRate(u32 sample_rate) {
    auto adjusted = parameters;
    adjusted.sample_rate = sample_rate;
    StartSampling(adjusted);
}

Samples DoubleShotInput::Read() {
    if (!sampling) return {};

    // MIC_U schedules a write every 15 guest samples, not every network packet.
    constexpr unsigned count = 15;
    const unsigned needed = (phase + count * gamepad::link_mic::SampleRate) /
                                parameters.sample_rate + (initialized ? 0 : 2);
    std::array<s16, 64> source{};
    const bool live = DoubleShot::Connected &&
                      gamepad::link_mic::HostBuffer.Read(std::span{source}.first(needed));
    unsigned cursor = 0;
    if (!live) {
        initialized = false;
        phase = 0;
        current = next = 0;
    } else if (!initialized) {
        current = source[cursor++];
        next = source[cursor++];
        initialized = true;
    }

    Samples out;
    out.reserve(count * (parameters.sample_size / 8));
    bool nonzero = false;
    for (unsigned i = 0; i < count; ++i) {
        const s32 sample = live ? current +
            (s64{next - current} * phase) / parameters.sample_rate : 0;
        nonzero |= sample != 0;
        if (parameters.sample_size == 8) {
            const s32 value = sample >> 8;
            out.push_back(static_cast<u8>(value +
                (parameters.sign == Signedness::Unsigned ? 128 : 0)));
        } else {
            const u16 value = static_cast<u16>(sample +
                (parameters.sign == Signedness::Unsigned ? 32768 : 0));
            out.push_back(static_cast<u8>(value));
            out.push_back(static_cast<u8>(value >> 8));
        }
        if (live) {
            phase += gamepad::link_mic::SampleRate;
            while (phase >= parameters.sample_rate) {
                phase -= parameters.sample_rate;
                current = next;
                next = source[cursor++];
            }
        }
    }
    ++gamepad::link_mic::GuestFed;
    if (nonzero) ++gamepad::link_mic::GuestNonzero;
    gamepad::link_mic::GuestConsumed += count;
    return out;
}

bool VerifyDoubleShotMicrophone() {
    using namespace gamepad::link_mic;
    const auto fill = [](s16 value, bool expired = false) {
        HostBuffer.Clear();
        std::array<std::uint8_t, Bytes> packet{};
        const auto word = std::bit_cast<u16>(value);
        for (unsigned i = 0; i < gamepad::link_mic::Samples; ++i) {
            packet[2*i] = static_cast<u8>(word);
            packet[2*i+1] = static_cast<u8>(word >> 8);
        }
        const auto now = Buffer::Clock::now() - std::chrono::seconds(expired ? 1 : 0);
        HostBuffer.Push(packet, now);
        HostBuffer.Push(packet, now);
    };
    bool passed = GetInputDetails(InputType::DoubleShot).type == InputType::DoubleShot;
    DoubleShotInput input;
    DoubleShot::Connected = true;
    for (const u32 rate : {32728u, 16364u, 10909u, 8182u}) {
        for (const u8 bits : {8, 16}) {
            for (const auto sign : {Signedness::Signed, Signedness::Unsigned}) {
                for (const s16 value : {-8192, 8192}) {
                    fill(value);
                    input.StartSampling({sign, bits, false, rate, 0, 4096});
                    for (unsigned block = 0; block < 4; ++block) {
                        const auto data = input.Read();
                        passed &= data.size() == 15u * (bits / 8);
                        for (unsigned i = 0; i < data.size(); i += bits / 8) {
                            const u16 actual = data[i] | (bits == 16 ? u16(data[i+1]) << 8 : 0);
                            const u16 expected = bits == 8 ? static_cast<u8>((value >> 8) +
                                (sign == Signedness::Unsigned ? 128 : 0)) :
                                static_cast<u16>(value + (sign == Signedness::Unsigned ? 32768 : 0));
                            passed &= actual == expected;
                        }
                    }
                    fill(value, true);
                    const auto silence = input.Read();
                    for (unsigned i = 0; i < silence.size(); ++i)
                        passed &= silence[i] == (sign == Signedness::Unsigned &&
                            (bits == 8 || i % 2 == 1) ? 128 : 0);
                    fill(value);
                    DoubleShot::Connected = false;
                    const auto disconnected = input.Read();
                    passed &= disconnected == silence;
                    DoubleShot::Connected = true;
                    input.AdjustSampleRate(rate);
                    passed &= input.Read() != silence;
                    input.StopSampling();
                    passed &= input.Read().empty() && !input.IsSampling();
                }
            }
        }
    }
    // A continuous ramp detects phase resets or source skips at 15-sample boundaries.
    for (const u32 rate : {32728u, 16364u, 10909u, 8182u}) {
        HostBuffer.Clear();
        for (unsigned block = 0; block < 4; ++block) {
            std::array<std::uint8_t, Bytes> packet{};
            for (unsigned i = 0; i < gamepad::link_mic::Samples; ++i) {
                const auto word = static_cast<u16>((block * gamepad::link_mic::Samples + i) * 16);
                packet[2*i] = static_cast<u8>(word);
                packet[2*i+1] = static_cast<u8>(word >> 8);
            }
            HostBuffer.Push(packet);
        }
        input.StartSampling({Signedness::Signed, 16, false, rate, 0, 4096});
        for (unsigned block = 0; block < 12; ++block) {
            const auto data = input.Read();
            for (unsigned i = 0; i < 15; ++i) {
                const auto expected = (u64{block * 15 + i} * SampleRate * 16) / rate;
                passed &= u64{data[2*i] | (u32{data[2*i+1]} << 8)} == expected;
            }
        }
    }
    input.StartSampling({Signedness::Signed, 16, false, 0, 0, 4096});
    passed &= !input.IsSampling() && input.Read().empty();
    HostBuffer.Clear();
    DoubleShot::Connected = false;
    return passed;
}
} // namespace AudioCore
