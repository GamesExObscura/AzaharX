// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "RadioClock.h"
#include <array>
#include <optional>
#include <span>
#include <vector>

namespace gamepad {
struct MediaDatagram {
    std::vector<std::uint8_t> bytes;
    std::uint32_t radio_epoch, not_before_offset_us, deadline_offset_us;
    unsigned chunk;
};
// Already encoded, headerless DRH chunks only. This API is NOT an H.264 encoder.
using DrhChunks = std::array<std::span<const std::uint8_t>, 5>;
std::optional<std::vector<MediaDatagram>> PacketizeVideo(const DrhChunks& chunks,
    const std::optional<RadioTime>& clock, bool idr, bool initial_frame,
    std::uint16_t& next_sequence, std::size_t maximum_payload = 1400);
// 384 or 416 stereo frames at 48 kHz, interleaved signed PCM. No resampling/TV mix.
std::optional<MediaDatagram> PacketizePadAudio(std::span<const std::int16_t> pcm,
    const std::optional<RadioTime>& clock, std::uint16_t& next_sequence, bool vibrate = false);
// Rumble is an ASTRM flag, including on silent 48 kHz packets, not a Wiimote RPC.
class RumbleLease {
public:
    bool Set(std::uint32_t epoch, bool on, std::uint64_t now_us, std::uint32_t duration_us);
    bool Active(std::uint32_t epoch, std::uint64_t now_us) const;
    void Reset() { epoch_=0; deadline_=start_=0; }
private:
    std::uint32_t epoch_{};
    std::uint64_t start_{}, deadline_{};
};
}
