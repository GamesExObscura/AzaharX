// SPDX-License-Identifier: MIT
#pragma once
#include <mutex>
#include <condition_variable>
#include <utility>
namespace doubleshot::device {
// Records remain atomic on USB. Audio/control waiting at a record boundary
// gets the next turn ahead of another picture.
class RecordWriter {
public:
    unsigned PendingUrgent(){std::lock_guard lock(mutex_);return urgent_;}
    template<class F> auto With(bool urgent,F&& fn){
        {std::unique_lock lock(mutex_);if(urgent)++urgent_;
            ready_.wait(lock,[&]{return !writing_&&(urgent||urgent_==0);});
            if(urgent)--urgent_;writing_=true;}
        struct Release{RecordWriter& owner;~Release(){std::lock_guard lock(owner.mutex_);owner.writing_=false;owner.ready_.notify_all();}} release{*this};
        return std::forward<F>(fn)();
    }
private:
    std::mutex mutex_;std::condition_variable ready_;unsigned urgent_{};bool writing_{};
};
}
