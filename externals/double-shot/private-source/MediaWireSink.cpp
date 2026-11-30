// SPDX-License-Identifier: MPL-2.0
#include "MediaWireSink.h"
#include "firmware/media_wire.h"

namespace gamepad {
bool MediaWireSink::TrySend(MediaPlane plane, std::uint32_t epoch,
                            std::span<const std::uint8_t> bytes, std::uint64_t deadline) noexcept {
    if (epoch!=epoch_ || !epoch_ || bytes.size()>GP_MEDIA_DATAGRAM_MAX) return false;
    const auto stamp=clock_.At(deadline);
    if (!stamp || stamp->radio_epoch!=epoch_ || stamp->uncertainty_us>2000) return false;
    std::uint8_t kind{};
    switch (plane) {
    case MediaPlane::Video: kind=GP_MEDIA_VIDEO; break;
    case MediaPlane::Audio: kind=GP_MEDIA_AUDIO; break;
    case MediaPlane::Format: kind=GP_MEDIA_FORMAT; break;
    default: return false;
    }
    std::array<std::uint8_t,GP_MEDIA_WIRE_CAPACITY> record{};
    const gp_media_view v{bytes.data(),static_cast<std::uint16_t>(bytes.size()),kind,
        token_,epoch_,stamp->low_microseconds,serial_};
    const auto size=gp_media_wire_encode(record.data(),record.size(),&v);
    if (!size || !wire_.TryWrite(std::span(record).first(size),deadline)) return false;
    ++serial_;
    return true;
}
}
