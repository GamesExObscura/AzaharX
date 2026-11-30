// SPDX-License-Identifier: MPL-2.0
#include "AsyncMediaUsb.h"
#include <algorithm>

namespace gamepad {
bool AsyncMediaUsb::TryWrite(std::span<const std::uint8_t> bytes,std::uint64_t deadline) noexcept {
    if (closed_ || failed_ || count_==Slots || deadline<now_ ||
        bytes.size()<=GP_MEDIA_WIRE_HEADER || bytes.size()>GP_MEDIA_WIRE_CAPACITY) return false;
    auto& slot=queue_[(head_+count_)%Slots];
    std::copy(bytes.begin(),bytes.end(),slot.bytes.begin());
    slot.size=bytes.size(); slot.deadline=deadline;
    ++count_;
    return true;
}
void AsyncMediaUsb::Clear() noexcept {
    for (auto& slot:queue_) slot={};
    head_=count_=0;
}
void AsyncMediaUsb::DiscardQueuedVideo() noexcept {
    if (closed_) return;
    std::size_t kept=in_flight_?1:0;
    for (std::size_t i=kept;i<count_;++i) {
        auto& slot=queue_[(head_+i)%Slots];
        // Byte 5 is the plane in the GPM1 wire header.
        // Byte 5 is the plane in the GPM1 wire header.
        if (slot.bytes[5]==GP_MEDIA_VIDEO || slot.bytes[5]==GP_MEDIA_FORMAT) continue;
        if (kept!=i) queue_[(head_+kept)%Slots]=slot;
        ++kept;
    }
    for (std::size_t i=kept;i<count_;++i) queue_[(head_+i)%Slots]={};
    count_=kept;
}
void AsyncMediaUsb::Close() noexcept {
    closed_=true;
    if (in_flight_ && !cancelled_) { transfer_.Cancel(); cancelled_=true; }
    if (!in_flight_) Clear();
}
void AsyncMediaUsb::Fail() noexcept { failed_=true; Close(); }
void AsyncMediaUsb::Pump(std::uint64_t now) noexcept {
    if (now<now_) Fail();
    else now_=now;
    if (in_flight_) {
        auto& slot=queue_[head_];
        if (!closed_ && now_>slot.deadline) Fail();
        const auto result=transfer_.Poll();
        if (result.state==MediaTransferResult::Pending) return;
        in_flight_=false;
        if (closed_) { Clear(); return; }
        if (result.state!=MediaTransferResult::Complete || result.bytes!=slot.size) { Fail(); return; }
        slot={};
        head_=(head_+1)%Slots; --count_;
    }
    if (!count_ || closed_) return;
    const auto& slot=queue_[head_];
    if (now_>slot.deadline || !transfer_.Start(std::span(slot.bytes).first(slot.size))) {
        Fail();
        return;
    }
    in_flight_=true;
}
}
