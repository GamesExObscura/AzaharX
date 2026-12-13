// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>
#include <mutex>
namespace gamepad::link_nfc {
struct Request { bool wanted{}; std::uint32_t generation{}; };
class Demand {
public:
    void Start() { std::lock_guard lock(mutex_); if(!request_.wanted){request_.wanted=true;if(!++request_.generation)++request_.generation;} }
    void Stop() { std::lock_guard lock(mutex_); request_.wanted=false; }
    Request Snapshot() const {std::lock_guard lock(mutex_);return request_;}
    bool Matches(std::uint32_t generation)const{const auto r=Snapshot();return r.wanted&&generation&&r.generation==generation;}
private:
    mutable std::mutex mutex_;Request request_;
};
inline Demand HostDemand;
}
