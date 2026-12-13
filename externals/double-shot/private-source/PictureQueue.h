// SPDX-License-Identifier: MIT
#pragma once
#include <mutex>
#include <optional>
#include <utility>
namespace doubleshot::device {
// One encoded lookahead in addition to the picture owned by the sender.
template<class T> class PictureQueue {
public:
    bool Available(){std::lock_guard guard(lock_);return !next_;}
    bool Push(T value){std::lock_guard guard(lock_);if(next_)return false;next_=std::move(value);return true;}
    std::optional<T> Take(){std::lock_guard guard(lock_);return std::exchange(next_,{});}
    template<class F> std::optional<T> TakeIf(F accept){std::lock_guard guard(lock_);if(!next_||!accept(*next_))return {};return std::exchange(next_,{});}
    void Clear(){std::lock_guard guard(lock_);next_.reset();}
private:std::mutex lock_;std::optional<T> next_;
};
}
