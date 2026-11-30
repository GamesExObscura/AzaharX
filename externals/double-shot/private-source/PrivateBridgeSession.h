// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "MediaWorker.h"
#include <memory>

namespace gamepad {
enum class BridgePhase { Opened, Ready, Pairing, Streaming, Stopping, Stopped, Fault };
enum class BridgeRelease { NotAttempted, NotNeeded, Confirmed, Unconfirmed };
struct BridgeSessionStatus {
    BridgePhase phase;
    BridgeRelease release;
    bool media_drained;
};

class BridgeMediaSource {
public:
    virtual ~BridgeMediaSource()=default;
    // Media-owner callback only. Do not block or perform synchronous encoding here.
    virtual void Feed(MediaWorker&,std::uint64_t now_us)=0;
};

// Owns a single explicit connection. Call the step functions on different
// serialized owners. They return the next steady-clock wake or no more work.
// Only RequestPair, RequestStop and Status are callable by a third thread.
class PrivateBridgeSession {
public:
    static constexpr std::uint64_t ControlPollUs=2000;
    PrivateBridgeSession(std::unique_ptr<ByteTransport>,std::unique_ptr<MediaTransfer>,std::uint32_t token,
        HostTimeSource time={},std::shared_ptr<const std::atomic_bool> cdc_cancel_lifetime={});
    ~PrivateBridgeSession(); // Owners must be quiesced before destruction. No implicit radio acknowledgement.
    bool RequestPair() noexcept;
    void RequestStop() noexcept;
    BridgeSessionStatus Status() const noexcept;
    std::optional<std::uint64_t> StepControl(std::uint64_t now_us);
    std::optional<std::uint64_t> StepMedia(std::uint64_t now_us,BridgeMediaSource* source=nullptr);
private:
    void Fault() noexcept;
    void FinishControl() noexcept;
    std::optional<std::uint64_t> DrainMedia(std::uint64_t now);

    const std::shared_ptr<const std::atomic_bool> cdc_cancel_lifetime_;
    std::unique_ptr<ByteTransport> cdc_;
    std::unique_ptr<MediaTransfer> transfer_;
    std::optional<HostProtocol> control_;
    const std::uint32_t token_;
    const HostTimeSource time_;
    std::optional<MediaFeedbackChannel> channel_;
    std::optional<MediaFeedbackPoller> poller_;
    std::optional<MediaWorker> worker_;
    std::optional<std::uint64_t> ping_;
    bool control_started_{};
    std::atomic<MediaFeedbackChannel*> published_{};
    std::atomic<BridgePhase> phase_{BridgePhase::Opened};
    std::atomic<BridgeRelease> release_{BridgeRelease::NotAttempted};
    std::atomic_bool pair_requested_{},stop_requested_{},fault_{},control_done_{},media_done_{},streaming_{};
};
}
