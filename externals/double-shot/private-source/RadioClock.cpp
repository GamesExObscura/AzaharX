// SPDX-License-Identifier: MPL-2.0
#include "RadioClock.h"
#include <limits>

namespace gamepad {
void RadioClock::Reset() { *this = {}; }
bool RadioClock::Observe(std::uint64_t send, std::uint64_t receive,
                         std::uint32_t low, std::uint32_t epoch) {
    if (!epoch || receive < send || receive-send > MaxRoundTripUs) return false;
    const auto half = (receive-send+1)/2;
    const auto midpoint = send+(receive-send)/2;
    if (epoch != epoch_) {
        candidate_ = ready_ = false; blocked_epoch_ = 0; epoch_ = epoch;
    }
    if (blocked_epoch_ == epoch) return false;
    if (candidate_ && midpoint <= midpoint_) return false; // Late/duplicate response.
    if (candidate_ && midpoint-midpoint_ <= MaxAgeUs) {
        const auto host_delta = midpoint-midpoint_;
        const auto unsigned_delta = static_cast<std::uint32_t>(low-low_);
        const std::int64_t radio_delta = unsigned_delta <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())
            ? unsigned_delta : static_cast<std::int64_t>(unsigned_delta)-(std::int64_t{1}<<32);
        const auto skew = radio_delta-static_cast<std::int64_t>(host_delta);
        const auto allowance = half+half_rtt_+250+host_delta/500;
        if (radio_delta < 0 || skew < -static_cast<std::int64_t>(allowance) ||
            skew > static_cast<std::int64_t>(allowance)) {
            candidate_ = ready_ = false; blocked_epoch_ = epoch; return false;
        }
        ready_ = true;
    } else ready_ = false; // Two fresh, consistent probes are needed after a gap.
    candidate_ = true; midpoint_ = midpoint; half_rtt_ = half; low_ = low;
    return true;
}
std::optional<RadioTime> RadioClock::At(std::uint64_t now) const {
    if (!ready_ || now < midpoint_ || now-midpoint_ > MaxAgeUs) return std::nullopt;
    const auto elapsed = now-midpoint_;
    return RadioTime{static_cast<std::uint32_t>(low_+elapsed),
        static_cast<std::uint32_t>(half_rtt_+250+elapsed/500), epoch_};
}
}
