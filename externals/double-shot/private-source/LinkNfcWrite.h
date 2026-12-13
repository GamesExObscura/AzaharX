// SPDX-License-Identifier: MIT
#pragma once
#include "../shared/PhysicalNfcPolicy.h"
#include <chrono>
#include <mutex>
#include <span>
#include <thread>
#include <utility>
namespace gamepad::link_nfc_write {
using Tag=doubleshot::physical_nfc::Tag;
constexpr unsigned NotReady=0xff03,Timeout=0xff01,Invalid=0xff02,Busy=0xff04;
inline std::uint64_t Now(){return std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
struct Request{std::uint32_t id{},generation{};Tag before{},after{};};
class Mailbox{
public:
    void Available(bool available,std::uint64_t now){std::lock_guard guard(lock_);available_=available;statusAt_=now;if(!available)Fail(NotReady);}
    std::uint64_t Mount(std::uint32_t generation,std::span<const std::uint8_t> tag){
        std::lock_guard guard(lock_);Fail(NotReady);if(!++token_)++token_;generation_=0;
        const auto now=Now();
        if(!available_||!statusAt_||now<statusAt_||now-statusAt_>500'000||!generation||!doubleshot::physical_nfc::ValidTag(tag))return 0;
        generation_=generation;std::copy(tag.begin(),tag.end(),tag_.begin());return token_;
    }
    void Unmount(){std::lock_guard guard(lock_);generation_=0;if(!++token_)++token_;Fail(NotReady);}
    void Disconnect(){std::lock_guard guard(lock_);available_=false;generation_=0;statusAt_=0;if(!++token_)++token_;Fail(NotReady);}
    bool Current(std::uint32_t generation,std::uint64_t now){std::lock_guard guard(lock_);return generation&&generation==generation_&&available_&&statusAt_&&now>=statusAt_&&now-statusAt_<=500'000;}
    unsigned Begin(std::uint64_t token,std::span<const std::uint8_t> bytes,std::uint32_t& id,std::uint64_t now){
        std::lock_guard guard(lock_);id=0;
        if(!generation_||token!=token_||!available_||!statusAt_||now<statusAt_||now-statusAt_>500'000)return NotReady;
        if(active_)return Busy;if(!doubleshot::physical_nfc::Update(tag_,bytes))return Invalid;
        request_={};request_.generation=generation_;request_.before=tag_;std::copy(bytes.begin(),bytes.end(),request_.after.begin());
        if(!++serial_)++serial_;id=request_.id=serial_;active_=true;sent_=done_=false;error_=0;deadline_=now+55'000'000;return 0;
    }
    bool TakeRequest(Request& out,std::uint64_t now){std::lock_guard guard(lock_);Expire(now);if(!active_||sent_||done_)return false;out=request_;sent_=true;return true;}
    bool Complete(std::uint32_t id,unsigned error){std::lock_guard guard(lock_);if(!active_||!sent_||done_||id!=request_.id)return false;error_=error;done_=true;return true;}
    bool TakeResult(std::uint32_t id,unsigned& error,std::uint64_t now){
        std::lock_guard guard(lock_);Expire(now);if(!active_||id!=request_.id){error=NotReady;return true;}
        if(!done_)return false;error=error_;if(!error)tag_=request_.after;active_=sent_=done_=false;request_={};return true;
    }
private:
    void Fail(unsigned error){if(active_){error_=error;done_=true;}}
    void Expire(std::uint64_t now){if(active_&&!done_&&now>=deadline_)Fail(Timeout);}
    std::mutex lock_;bool available_{},active_{},sent_{},done_{};unsigned error_{};
    std::uint64_t statusAt_{},deadline_{},token_{};std::uint32_t generation_{},serial_{};Tag tag_{};Request request_{};
};
inline Mailbox HostMailbox;
template<class Yield>unsigned SaveResult(std::uint64_t token,std::span<const std::uint8_t> bytes,Yield&& yield){
    std::uint32_t id{};if(const auto error=HostMailbox.Begin(token,bytes,id,Now()))return error;
    unsigned error{};while(!HostMailbox.TakeResult(id,error,Now()))yield();return error;
}
inline unsigned SaveResult(std::uint64_t token,std::span<const std::uint8_t> bytes){return SaveResult(token,bytes,[]{std::this_thread::sleep_for(std::chrono::milliseconds(1));});}
template<class Yield>bool Save(std::uint64_t token,std::span<const std::uint8_t> bytes,Yield&& yield){return !SaveResult(token,bytes,std::forward<Yield>(yield));}
inline bool Save(std::uint64_t token,std::span<const std::uint8_t> bytes){return Save(token,bytes,[]{std::this_thread::sleep_for(std::chrono::milliseconds(1));});}
}
