// SPDX-License-Identifier: MIT
#pragma once
#include "DeviceProtocol.h"
#include <deque>
#include <mutex>
namespace doubleshot::camera_check {
class ReceiveQueue {
public:
    static constexpr unsigned Capacity=512;
    bool Push(const device::Record& record,std::uint64_t receivedAt=0){
        std::lock_guard lock(mutex_);
        if(records_.size()==Capacity){++dropped_;return false;}
        records_.push_back({record,receivedAt});peak_=std::max(peak_,unsigned(records_.size()));return true;
    }
    bool Pop(device::Record& record,std::uint64_t* receivedAt=nullptr){
        std::lock_guard lock(mutex_);if(records_.empty())return false;
        record=std::move(records_.front().record);if(receivedAt)*receivedAt=records_.front().receivedAt;
        records_.pop_front();return true;
    }
    unsigned Dropped(){std::lock_guard lock(mutex_);return dropped_;}
    unsigned Peak(){std::lock_guard lock(mutex_);return peak_;}
private:
    struct Received {device::Record record;std::uint64_t receivedAt;};
    std::mutex mutex_;std::deque<Received> records_;unsigned dropped_{},peak_{};
};
}
