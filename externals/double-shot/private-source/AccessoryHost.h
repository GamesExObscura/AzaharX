// SPDX-License-Identifier: MIT
#pragma once
#include "AccessoryWire.h"
namespace doubleshot::accessory {
class MicPcm {
public:
    template<class F> bool Feed(const std::uint8_t* p,unsigned n,std::uint64_t now,F&& emit){
        unsigned seq{};if(!MicrophonePacket(p,n,seq))return false;
        if(have_&&seq==last_)return false;
        if(have_&&(seq!=((last_+1)&1023)||now<at_||now-at_>100000))Reset();
        last_=seq;at_=now;
        for(unsigned i=8;i<n;i+=2){
            const auto value=std::int16_t(Le16(p+i));if(!have_)previous_=value;
            Put16(pcm_.data()+used_,unsigned((int(previous_)+value)/2));used_+=2;
            Put16(pcm_.data()+used_,unsigned(value));used_+=2;previous_=value;have_=true;
            if(used_==640){emit(pcm_);used_=0;}
        }
        return true;
    }
    void Reset(){have_=false;used_=0;at_=0;}
private:
    std::array<std::uint8_t,640> pcm_{};unsigned used_{},last_{};std::int16_t previous_{};bool have_{};std::uint64_t at_{};
};
// Read-only scan. Fetch READ_T2T before shutdown; cancellation aborts and drains
// the pending operation before shutdown. RESULT_CHECK must not consume tag data.
class NfcScan {
public:
    bool Begin(std::uint64_t now){if(stage_)return false;stage_=1;waiting_=complete_=false;deadline_=now+8'000'000;due_=now;error_=0;return true;}
    template<class Send> void Poll(std::uint64_t now,Send&& send){
        if(!stage_)return;
        if(now>=deadline_){
            error_=Timeout;complete_=false;waiting_=false;
            if(stage_>=4){stage_=0;return;}
            Cleanup(now);
        }
        if(waiting_||now<due_)return;
        std::array<std::uint8_t,64> data{};unsigned n=1;
        if(stage_==1){data[0]=0;data[1]=1;n=2;}
        else if(stage_==2){data=ReadStart();n=unsigned(data.size());}
        else if(stage_==3||stage_==5)data[0]=0x15;
        else if(stage_==4)data[0]=5;
        else data[0]=6;
        if(send(data.data(),n)){if(stage_==1)mayBeOn_=true;waiting_=true;due_=now+100000;}
    }
    bool Reply(unsigned error,const std::uint8_t* p,unsigned n,std::uint64_t now){
        if(!stage_||!waiting_)return false;waiting_=false;
        const auto result=error?error:!n?unsigned(NotReady):unsigned(p[0]);
        if(result==Busy||(!error&&n&&p[0]==8)){due_=now+100000;return false;}
        if(stage_==4){stage_=5;due_=now;return false;}
        if(stage_==5){stage_=6;due_=now;return false;}
        if(stage_==6){
            if(!result){stage_=0;mayBeOn_=false;return true;}
            // Do not claim successful cleanup after a rejected shutdown.
            complete_=false;if(!error_)error_=result;stage_=4;due_=now+100000;return false;
        }
        if(result){error_=result;Cleanup(now);return false;}
        if(stage_==3){if(!AmiiboRead(p,n,tag_))error_=Unsupported;else complete_=true;stage_=6;deadline_=now+5'000'000;}
        else ++stage_;
        return false;
    }
    bool Take(std::array<std::uint8_t,540>& tag){if(stage_||!complete_||error_)return false;tag=tag_;complete_=false;return true;}
    bool Active()const{return stage_!=0;}
    unsigned Error()const{return error_;}
    // Return true if a cleanup RPC is already in flight and should be retained.
    bool Stop(std::uint64_t now){complete_=false;error_=NotReady;if(stage_>=4)return waiting_;
        if(mayBeOn_)Cleanup(now);else{stage_=0;waiting_=false;}return false;}
    void Cancel(){stage_=0;waiting_=complete_=mayBeOn_=false;}
private:
    void Cleanup(std::uint64_t now){stage_=4;waiting_=complete_=false;due_=now;deadline_=now+5'000'000;}
    unsigned stage_{},error_{};bool waiting_{},complete_{},mayBeOn_{};std::uint64_t due_{},deadline_{};std::array<std::uint8_t,540> tag_{};
};
}
