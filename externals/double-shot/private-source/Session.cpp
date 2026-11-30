// SPDX-License-Identifier: MPL-2.0
#include "Session.h"
#include <limits>

namespace gamepad {
std::optional<std::uint64_t> Session::Begin() {
    std::scoped_lock lock(mutex_);
    if (state_ != State::Idle || generation_ == std::numeric_limits<std::uint64_t>::max()) return std::nullopt;
    ++generation_; state_ = State::Connecting; capabilities_ = 0; input_.reset();
    return generation_;
}
bool Session::BackendReady(std::uint64_t generation, std::uint32_t capabilities) {
    std::scoped_lock lock(mutex_);
    if (state_ != State::Connecting || generation != generation_ ||
        !(capabilities & static_cast<std::uint32_t>(Feature::Input)) || (capabilities & ~AllFeatures)) return false;
    capabilities_ = capabilities; state_ = State::Connected;
    return true;
}
bool Session::AcceptInput(std::uint64_t generation, std::span<const std::uint8_t> bytes,
                          Clock::time_point now) {
    auto decoded = DecodeInput(bytes);
    if (!decoded) return false;
    std::scoped_lock lock(mutex_);
    if (state_ != State::Connected || generation != generation_ || (input_ && now < last_input_)) return false;
    input_ = std::move(decoded); last_input_ = now;
    return true;
}
Snapshot Session::Read(Clock::time_point now,Clock::duration timeout) const {
    std::scoped_lock lock(mutex_);
    Snapshot result{state_, generation_, capabilities_, std::nullopt};
    if (state_ == State::Connected && input_ && now >= last_input_ && now - last_input_ < timeout)
        result.input = input_;
    return result;
}
void Session::RequestDisconnect() {
    std::scoped_lock lock(mutex_);
    input_.reset(); capabilities_ = 0;
    if (state_ != State::Idle) state_ = State::Releasing;
}
bool Session::BackendReleased(std::uint64_t generation) {
    std::scoped_lock lock(mutex_);
    if (generation != generation_ || (state_ != State::Releasing && state_ != State::Fault)) return false;
    input_.reset(); capabilities_ = 0; state_ = State::Idle;
    return true;
}
void Session::BackendFailed(std::uint64_t generation) {
    std::scoped_lock lock(mutex_);
    if (generation != generation_ || state_ == State::Idle) return;
    input_.reset(); capabilities_ = 0; state_ = State::Fault;
}
bool Session::MayUse(Feature feature, bool guest_requested, bool user_allowed) const {
    std::scoped_lock lock(mutex_);
    const auto bit = static_cast<std::uint32_t>(feature);
    return state_ == State::Connected && guest_requested && user_allowed &&
        bit && !(bit & (bit - 1)) && !(bit & ~AllFeatures) && (capabilities_ & bit);
}
} // namespace gamepad
