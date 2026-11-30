// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "MediaSender.h"
#include "firmware/media_egress.h"

namespace gamepad {
// Media-worker handler for snapshots delivered by HostProtocol on the CDC
// worker. The caller owns cross-thread delivery and the polling cadence.
class MediaRecovery {
public:
    MediaRecovery(std::uint32_t token,std::uint32_t epoch):token_(token),epoch_(epoch) {}
    bool Apply(const gp_media_feedback& feedback,MediaSender& sender) {
        if (closed_ || !token_ || !epoch_ || feedback.token!=token_ || feedback.epoch!=epoch_ ||
            feedback.fault>1) return false;
        const auto delta=feedback.refresh_generation-generation_;
        if (delta>=0x80000000u) return false;
        generation_=feedback.refresh_generation;
        if (feedback.fault) { sender.Stop(); closed_=true; }
        else if (delta) sender.RequestIdr();
        return true;
    }
private:
    const std::uint32_t token_,epoch_;
    std::uint32_t generation_{};
    bool closed_{};
};
}
