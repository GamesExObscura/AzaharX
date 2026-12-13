// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <span>

namespace gamepad::link_mic {
constexpr unsigned SampleRate=32000, Samples=320, Bytes=Samples*2;
inline std::atomic_uint GuestInit{},GuestOpen{},GuestFed{},GuestNonzero{},GuestConsumed{};
// Set by the private Cemu device-mode setup and authenticated physical receiver.
// It stays set across a dropped link so absence never selects the PC microphone.
inline std::atomic_bool PhysicalMode{};
inline std::atomic_uint PhysicalZeroFill{};

class Buffer {
public:
    using Clock=std::chrono::steady_clock;
    void Push(std::span<const std::uint8_t> bytes,Clock::time_point now=Clock::now()) {
        if (bytes.size()!=Bytes) return;
        std::scoped_lock lock(mutex_);
        if (now>=expires_) { read_=size_=0; primed_=false; }
        while (size_+Samples>samples_.size()) { read_=(read_+1)%samples_.size(); --size_; }
        for (unsigned i=0;i<Samples;++i) {
            const auto word=static_cast<std::uint16_t>(bytes[2*i]|(unsigned{bytes[2*i+1]}<<8));
            samples_[(read_+size_)%samples_.size()]=std::bit_cast<std::int16_t>(word);
            ++size_;
        }
        expires_=now+std::chrono::milliseconds(120);
    }
    bool Read(std::span<std::int16_t> out,Clock::time_point now=Clock::now()) {
        // The guest reads this path only while its microphone service samples.
        // Request data even before the first remote samples arrive.
        Request(now);
        std::scoped_lock lock(mutex_);
        if (now>=expires_) { read_=size_=0; primed_=false; return false; }
        if (size_<out.size()) primed_=false;
        if (!primed_ && size_>=Samples*2) primed_=true;
        const auto count=primed_?std::min(size_,out.size()):0u;
        for (std::size_t i=0;i<count;++i) out[i]=samples_[(read_+i)%samples_.size()];
        read_=(read_+count)%samples_.size(); size_-=count;
        std::fill(out.begin()+count,out.end(),std::int16_t{});
        return true;
    }
    bool Requested(Clock::time_point now=Clock::now())const {
        const auto until=requested_until_.load(std::memory_order_relaxed);
        return until&&Tick(now)<until&&Tick(now)>=until-350'000;
    }
    void Request(Clock::time_point now=Clock::now()) {requested_until_.store(Tick(now)+350'000,std::memory_order_relaxed);}
    void Stop(){Clear();requested_until_.store(0,std::memory_order_relaxed);}
    void Clear() {
        std::scoped_lock lock(mutex_);
        read_=size_=0; primed_=false; expires_={};
    }
private:
    static std::int64_t Tick(Clock::time_point now){
        return std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
    }
    std::atomic_int64_t requested_until_{};
    std::mutex mutex_;
    std::array<std::int16_t,Samples*4> samples_{};
    std::size_t read_{},size_{};
    bool primed_{};
    Clock::time_point expires_{};
};
inline Buffer HostBuffer;
}
