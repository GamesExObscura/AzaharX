// SPDX-License-Identifier: MPL-2.0
#include "PrivateBridgeSession.h"
#include "media_feedback_wire.h"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace gamepad {
namespace {
constexpr auto Required=GP_CAP_SEEDED_PAIR|GP_CAP_MEDIA_FEEDBACK|GP_CAP_MEDIA_CLOCK;
ByteTransport& Require(ByteTransport* cdc,const MediaTransfer* media,std::uint32_t token) {
    if (!cdc || !media || !token) throw std::invalid_argument("Private bridge requires both interfaces and a session token");
    return *cdc;
}
std::uint64_t Wake(std::uint64_t now,std::uint64_t delay) { return now+std::min(delay,UINT64_MAX-now); }
}

PrivateBridgeSession::PrivateBridgeSession(std::unique_ptr<ByteTransport> cdc,std::unique_ptr<MediaTransfer> media,
    std::uint32_t token,HostTimeSource time,std::shared_ptr<const std::atomic_bool> cancel)
    :cdc_cancel_lifetime_(std::move(cancel)),cdc_(std::move(cdc)),transfer_(std::move(media)),
     control_(std::in_place,Require(cdc_.get(),transfer_.get(),token)),token_(token),time_(time) {}

PrivateBridgeSession::~PrivateBridgeSession() {
    if (worker_) worker_->Stop();
}

bool PrivateBridgeSession::RequestPair() noexcept {
    return !stop_requested_ && phase_==BridgePhase::Ready && !pair_requested_.exchange(true);
}

void PrivateBridgeSession::RequestStop() noexcept {
    stop_requested_=true;
    if (auto* channel=published_.load()) channel->Stop();
}

void PrivateBridgeSession::Fault() noexcept { fault_=true; RequestStop(); }

BridgeSessionStatus PrivateBridgeSession::Status() const noexcept {
    const bool drained=media_done_.load();
    if (control_done_ && drained) return {fault_?BridgePhase::Fault:BridgePhase::Stopped,release_,true};
    if (stop_requested_) return {BridgePhase::Stopping,release_,drained};
    return {streaming_?BridgePhase::Streaming:phase_.load(),release_,drained};
}

void PrivateBridgeSession::FinishControl() noexcept {
    RequestStop();
    try {
        if (!control_started_) release_=BridgeRelease::NotNeeded;
        else if (control_->Release()) release_=BridgeRelease::Confirmed;
        else { release_=BridgeRelease::Unconfirmed; fault_=true; }
    } catch (...) { release_=BridgeRelease::Unconfirmed; fault_=true; }
    poller_.reset(); control_.reset(); cdc_.reset(); control_done_=true;
}

std::optional<std::uint64_t> PrivateBridgeSession::StepControl(std::uint64_t now) {
    if (control_done_) return {};
    try {
        if (!stop_requested_ && phase_==BridgePhase::Opened) {
            control_started_=true;
            if (!control_->Connect(token_) || !control_->CanPair() || (control_->Capabilities()&Required)!=Required) Fault();
            else { ping_=now; phase_=BridgePhase::Ready; }
        } else if (!stop_requested_ && phase_==BridgePhase::Ready) {
            if (pair_requested_) {
                if (!control_->Pair()) Fault();
                else if (const auto identity=control_->MediaSession()) {
                    channel_.emplace(*identity);
                    poller_.emplace(*control_,*channel_,time_);
                    published_=&*channel_; phase_=BridgePhase::Pairing;
                } else Fault();
            } else if (!ping_ || now-*ping_>=MediaFeedbackPoller::HeartbeatIntervalUs) {
                ping_=now;
                if (!control_->Ping()) Fault();
            }
        } else if (!stop_requested_ && poller_ && !poller_->Poll(now) && !stop_requested_) Fault();
    } catch (...) { Fault(); }
    if (stop_requested_) { FinishControl(); return {}; }
    return Wake(now,ControlPollUs);
}

std::optional<std::uint64_t> PrivateBridgeSession::DrainMedia(std::uint64_t now) {
    streaming_=false;
    if (worker_) {
        worker_->Stop();
        if (!worker_->Drained()) {
            const auto wake=worker_->Pump(now);
            if (!worker_->Drained()) return wake;
        }
        worker_.reset();
    }
    transfer_.reset(); media_done_=true;
    return {};
}

std::optional<std::uint64_t> PrivateBridgeSession::StepMedia(std::uint64_t now,BridgeMediaSource* source) {
    if (media_done_) return {};
    if (stop_requested_) return DrainMedia(now);
    if (!worker_) {
        auto* channel=published_.load();
        if (!channel) return Wake(now,ControlPollUs);
        worker_.emplace(*channel,*transfer_);
    }
    try {
        const auto wake=worker_->Pump(now);
        if (!stop_requested_ && !wake) Fault();
        if (stop_requested_) return DrainMedia(now);
        streaming_=worker_->Active();
        if (streaming_ && source) source->Feed(*worker_,now);
        if (stop_requested_) return DrainMedia(now);
        return wake;
    } catch (...) {
        Fault();
        return DrainMedia(now);
    }
}
}
