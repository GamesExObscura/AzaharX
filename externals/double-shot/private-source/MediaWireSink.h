// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "MediaSender.h"

namespace gamepad {
class MediaByteSink {
public:
    virtual ~MediaByteSink() = default;
    // Must own/copy the entire record on success. No USB control traffic here.
    virtual bool TryWrite(std::span<const std::uint8_t> record,
                          std::uint64_t deadline_us) noexcept = 0;
};

class MediaWireSink final : public MediaSink {
public:
    MediaWireSink(const RadioClock& clock, MediaByteSink& wire, std::uint32_t token,
                  std::uint32_t epoch):clock_(clock),wire_(wire),token_(token),epoch_(epoch) {}
    bool TrySend(MediaPlane plane, std::uint32_t epoch,
        std::span<const std::uint8_t> bytes, std::uint64_t deadline_us) noexcept override;
private:
    const RadioClock& clock_;
    MediaByteSink& wire_;
    const std::uint32_t token_,epoch_;
    std::uint32_t serial_{};
};
}
