// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "MediaPackets.h"
#include <array>

namespace gamepad {
enum class MediaPlane { Video, Audio, Format };

class MediaSink {
public:
    virtual ~MediaSink() = default;
    // Nonblocking whole-datagram admission. True means copied/owned before
    // returning, false means nothing accepted. Do not reenter the sender.
    // The adapter must honor the steady-clock deadline, epoch and plane.
    virtual bool TrySend(MediaPlane plane, std::uint32_t epoch,
        std::span<const std::uint8_t> bytes, std::uint64_t deadline_us) noexcept = 0;
};

// Single-owner media pump, separate from USB control. Call Start only for a
// verified live session; Stop on disconnect. No sockets, radio or thread here.
class MediaSender {
public:
    static constexpr std::size_t AudioSamples = 832; // 416 interleaved stereo frames
    static constexpr std::size_t AudioCapacity = 3;
    static constexpr std::uint64_t VideoLeadUs = 5000;

    bool Start(std::uint32_t epoch, std::uint64_t now_us);
    void Stop();
    // Reference 0 denotes an IDR; a P frame must name the encoder picture it
    // actually references. Rejected frames never evict an admitted picture.
    bool QueueVideo(std::uint64_t picture, std::uint64_t reference,
        std::uint64_t captured_us, const DrhChunks& chunks);
    bool QueueAudio(std::span<const std::int16_t> pcm);
    bool AudioSlotEmpty() const { return audio_count_ == 0; }
    bool SetRumble(bool on, std::uint64_t now_us, std::uint32_t duration_us);
    void RequestIdr();
    bool NeedsIdr() const { return last_picture_ == 0; }
    std::uint64_t VideoReference() const { return active_ ? active_->id : last_picture_; }
    bool HasPendingVideo() const { return pending_.has_value(); }
    // Returns next useful wake time. Missing, stale or wrong-epoch TSF stops
    // output and clears queued data; a new explicit Start is required.
    std::optional<std::uint64_t> Pump(std::uint64_t now_us, const RadioClock& clock, MediaSink& sink);

private:
    struct Picture {
        std::uint64_t id, reference, captured;
        std::vector<MediaDatagram> packets;
        std::size_t next{};
    };
    struct Slot {
        std::uint64_t start;
        std::uint32_t stamp;
    };
    void DropVideo();
    void PumpAudio(std::uint64_t now, const RadioTime& clock, MediaSink& sink);
    void PumpFormat(std::uint64_t now, const RadioTime& clock, MediaSink& sink);
    void PumpVideo(std::uint64_t now, MediaSink& sink);

    std::uint32_t epoch_{};
    std::uint64_t last_now_{}, audio_at_{}, format_at_{}, active_at_{};
    std::uint64_t last_picture_{}, newest_picture_{};
    std::uint16_t video_seq_{}, audio_seq_{};
    unsigned audio_fraction_{}, format_fraction_{};
    std::uint32_t active_stamp_{};
    bool post_idr_{};
    std::optional<Slot> slot_;
    std::optional<Picture> pending_, active_;
    std::array<std::array<std::int16_t, AudioSamples>, AudioCapacity> audio_{};
    std::size_t audio_head_{}, audio_count_{};
    RumbleLease rumble_;
};
}
