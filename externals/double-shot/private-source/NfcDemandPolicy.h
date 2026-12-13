// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
namespace doubleshot::nfc {
// A generation belongs to one guest StartDetection/StopDetection interval.
// Renewals keep the lease alive; they never create a second placement.
class Demand {
public:
    void Observe(bool wanted,std::uint32_t generation,std::uint64_t now){
        if(generation_!=generation||!wanted){Invalidate();delivered_=false;retry_=0;}
        generation_=generation;until_=wanted&&generation?now+600000:0;
    }
    bool Ready(std::uint64_t now,bool active,bool available,bool busy){
        if(!active||!available||!until_||now>=until_){Invalidate();return false;}
        if(pending_&&now>=pending_until_){Invalidate();retry_=now+500000;}
        return !cancel_&&!pending_&&!delivered_&&!busy&&now>=retry_;
    }
    void Started(std::uint32_t id,std::uint64_t now=0){pending_=id;pending_until_=now?now+16000000:UINT64_MAX;}
    std::uint32_t Complete(std::uint32_t id,unsigned error,std::uint64_t now){
        if(!id||id!=pending_)return 0;pending_=0;
        if(error||!until_||now>=until_){retry_=now+500000;return 0;}
        delivered_=true;return generation_;
    }
    void Placement(bool accepted,std::uint64_t now){if(!accepted){delivered_=false;retry_=now+500000;}}
    void Digital(){Invalidate();delivered_=true;}
    void Disconnect(){Invalidate();until_=0;}
    bool CancelNeeded()const{return cancel_;}
    void Cancelled(){cancel_=false;}
private:
    void Invalidate(){if(pending_){pending_=0;cancel_=true;}}
    std::uint32_t generation_{},pending_{};std::uint64_t until_{},retry_{},pending_until_{};bool cancel_{},delivered_{};
};
}
