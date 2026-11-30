// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "MediaWireSink.h"
#include "firmware/media_wire.h"

namespace gamepad {
struct MediaTransferResult {
    enum State { Pending, Complete, Failed } state;
    std::size_t bytes{};
};
class MediaTransfer {
public:
    virtual ~MediaTransfer() = default;
    // Copy into owned backing storage. No references into the caller's queue.
    virtual bool Start(std::span<const std::uint8_t> bytes) noexcept = 0;
    virtual MediaTransferResult Poll() noexcept = 0;
    virtual void Cancel() noexcept = 0;
};

// Single media worker, separate from the CDC control worker. Never blocks
// waiting for completion. A partial write faults the lane; it is not retried.
class AsyncMediaUsb final : public MediaByteSink {
public:
    static constexpr std::size_t Slots = 4;
    explicit AsyncMediaUsb(MediaTransfer& transfer):transfer_(transfer) {}
    AsyncMediaUsb(const AsyncMediaUsb&)=delete;
    AsyncMediaUsb& operator=(const AsyncMediaUsb&)=delete;
    bool TryWrite(std::span<const std::uint8_t> record,std::uint64_t deadline_us) noexcept override;
    void Pump(std::uint64_t now_us) noexcept;
    // Remove only whole, not-yet-submitted video and format records.
    void DiscardQueuedVideo() noexcept;
    void Close() noexcept;
    bool Drained() const { return !in_flight_ && !count_; }
    bool Failed() const { return failed_; }
private:
    struct Slot {
        std::array<std::uint8_t,GP_MEDIA_WIRE_CAPACITY> bytes{};
        std::uint64_t deadline{};
        std::size_t size{};
    };
    void Fail() noexcept;
    void Clear() noexcept;
    MediaTransfer& transfer_;
    std::array<Slot,Slots> queue_{};
    std::size_t head_{},count_{};
    std::uint64_t now_{};
    bool in_flight_{},closed_{},failed_{},cancelled_{};
};
}
