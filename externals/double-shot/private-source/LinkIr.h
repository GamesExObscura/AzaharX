// SPDX-License-Identifier: MIT
// One bounded request from guest IR APIs to an authenticated physical receiver.
#pragma once
#include "../shared/IrTransport.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <span>
namespace gamepad::link_ir {
inline constexpr unsigned NotReady=0xff03,Timeout=0xff01,Invalid=0xff02,Busy=0xff04;
inline std::uint64_t Now(){return std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
struct Status{bool available{},tvMenu{};unsigned flags{};};
struct Request{std::uint32_t id{};unsigned bytes{};std::array<std::uint8_t,520> data{};};
struct Result{unsigned error{},bytes{};std::array<std::uint8_t,520> data{};};
class Mailbox {
public:
    void StatusReport(bool available,unsigned flags,bool tvMenu,std::uint64_t now){
        std::lock_guard guard(lock_);available_=available;status_=flags&3;tvMenu_=tvMenu;statusAt_=now;
        if(!(status_&1))eventCleared_=false;
        if(!available){lease_=false;Fail(NotReady);}
    }
    Status ReadStatus(std::uint64_t now)const{
        std::lock_guard guard(lock_);return ReadStatusLocked(now);
    }
    void Disconnect(){std::lock_guard guard(lock_);available_=lease_=eventCleared_=false;status_=0;statusAt_=0;tvMenu_=false;Fail(NotReady);}
    // VPADBASE masks its local event across two sampling passes. Do not keep
    // masking indefinitely if the network misses a brief physical low level.
    void ClearEvent(){std::lock_guard guard(lock_);eventCleared_=true;eventClearUntil_=Now()+16'000;}
    unsigned Begin(std::span<const std::uint8_t> command,std::uint32_t& id,std::uint64_t now){
        std::lock_guard guard(lock_);id=0;
        if(!doubleshot::ir_transport::Request(command.data(),unsigned(command.size())))return Invalid;
        if(!ReadStatusLocked(now).available)return NotReady;
        if(active_)return Busy;
        request_={};if(!++serial_)++serial_;id=request_.id=serial_;request_.bytes=unsigned(command.size());std::copy(command.begin(),command.end(),request_.data.begin());
        active_=true;sent_=done_=false;result_={};
        const auto timeout=command[0]==0?doubleshot::ir_transport::Be16(command.data()+1)+500u:1500u;
        deadline_=now+(std::uint64_t(timeout)+1000)*1000;
        if(command[0]==0)lease_=true;else if(command[0]==3)lease_=false;
        return 0;
    }
    bool TakeRequest(Request& out,std::uint64_t now){
        std::lock_guard guard(lock_);Expire(now);if(!active_||sent_||done_)return false;out=request_;sent_=true;return true;
    }
    bool Complete(std::uint32_t id,unsigned transport,std::span<const std::uint8_t> data){
        std::lock_guard guard(lock_);if(!active_||done_||request_.id!=id||!sent_)return false;
        result_={};result_.error=transport;
        if(!transport&&!doubleshot::ir_transport::Reply(request_.data[0],data.data(),unsigned(data.size())))result_.error=Invalid;
        if(!result_.error){result_.bytes=unsigned(data.size());std::copy(data.begin(),data.end(),result_.data.begin());}
        if(request_.data[0]==0&&(result_.error||!result_.bytes||result_.data[0]))lease_=false;
        done_=true;return true;
    }
    // false means pending; caller bounds waits by this mailbox's deadline.
    bool TakeResult(std::uint32_t id,Result& out,std::uint64_t now){
        std::lock_guard guard(lock_);Expire(now);
        if(!active_||request_.id!=id){out={};out.error=NotReady;return true;}
        if(!done_)return false;out=result_;active_=sent_=done_=false;request_={};result_={};return true;
    }
    bool Lease(std::uint64_t now){std::lock_guard guard(lock_);Expire(now);return lease_&&ReadStatusLocked(now).available;}
    void Stop(){std::lock_guard guard(lock_);lease_=active_=sent_=done_=false;request_={};result_={};}
private:
    Status ReadStatusLocked(std::uint64_t now)const{
        if(!available_||!statusAt_||now<statusAt_||now-statusAt_>500'000)return {};
        return {true,tvMenu_,status_&~unsigned(eventCleared_&&now<eventClearUntil_)};
    }
    void Fail(unsigned error){if(active_&&!done_){result_={};result_.error=error;done_=true;}}
    void Expire(std::uint64_t now){if(active_&&!done_&&now>=deadline_){Fail(Timeout);if(request_.data[0]==0)lease_=false;}}
    mutable std::mutex lock_;bool available_{},tvMenu_{},lease_{},active_{},sent_{},done_{},eventCleared_{};unsigned status_{};
    std::uint64_t statusAt_{},deadline_{},eventClearUntil_{};std::uint32_t serial_{};Request request_{};Result result_{};
};
inline Mailbox HostMailbox;
}
