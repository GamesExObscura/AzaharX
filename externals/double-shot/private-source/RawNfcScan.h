// SPDX-License-Identifier: MIT
#pragma once
#include "AccessoryExtended.h"
#include <array>
namespace doubleshot::accessory {
// Read 532 readable NTAG215 bytes. Password/PACK pages are neither read nor
// invented. Both emulators already accept the standard 532-byte dump format.
class RawNfcScan {
    enum Stage {Off,Startup,WaitInitialized,Issue,ReadResult,Shutdown,Abort,Drain};
public:
    bool Begin(std::uint64_t now){if(stage_!=Off)return false;stage_=Startup;part_=error_=0;waiting_=complete_=valid_=cancelAfterReply_=initialized_=discovered_=haveUid_=false;inputStamp_=0;deadline_=now+12'000'000;due_=now;return true;}
    void Input(unsigned flags,std::uint64_t stamp){initialized_=(flags&2)!=0;inputStamp_=stamp;}
    template<class Send>void Poll(std::uint64_t now,Send&& send){
        if(stage_==Off)return;
        if(now>=deadline_){
            if(stage_==Abort||stage_==Drain||stage_==Shutdown){Cancel();error_=Timeout;return;}
            error_=Timeout;Cleanup(now);
        }
        if(stage_==WaitInitialized){
            if(!initialized_||!inputStamp_||now<inputStamp_||now-inputStamp_>100'000)return;
            stage_=Issue;due_=now;
        }
        if(waiting_||now<due_)return;
        std::array<std::uint8_t,524> request{};unsigned n=1;bool extended=false;
        if(stage_==Startup){request[0]=0;request[1]=1;n=2;}
        else if(stage_==Issue){
            extended=true;n=unsigned(request.size());request[0]=0x0a;request[1]=part_==0&&!discovered_;
            PutBe16(request.data()+2,1000);request[6]=1;request[7]=0xf4; // 500 ms
            const auto length=Expected();PutBe16(request.data()+10,length);
            if(part_==0){PutBe16(request.data()+8,1);request[12]=0x60;}
            // The physical Broadcom passthrough truncates a 512-byte RF read.
            // Read at most 32 pages (128 bytes) per transaction instead.
            else if(part_>=1&&part_<=5){PutBe16(request.data()+8,3);request[12]=0x3a;request[13]=std::uint8_t((part_-1)*32);request[14]=std::uint8_t(std::min(part_*32-1,132u));}
            else{PutBe16(request.data()+8,2);request[12]=0x30;request[13]=0;}
        }else if(stage_==ReadResult||stage_==Drain){extended=true;request[0]=0x0b;}
        else request[0]=stage_==Abort?5:6;
        if(send(extended,request.data(),n)){waiting_=true;due_=now+20'000;}
    }
    void Reply(unsigned transport,const std::uint8_t* p,unsigned n,std::uint64_t now){
        if(stage_==Off||!waiting_)return;waiting_=false;
        if(cancelAfterReply_){cancelAfterReply_=false;Cleanup(now);return;}
        const auto result=transport?transport:!p||!n?unsigned(NotReady):unsigned(p[0]);
        if(stage_==Abort){stage_=Drain;due_=now;return;}
        if(stage_==Drain){if(result==8){due_=now+20'000;return;}stage_=Shutdown;due_=now;return;}
        if(stage_==Shutdown){
            if(!result){stage_=Off;complete_=valid_&&!error_;return;}
            valid_=false;if(!error_)error_=result;stage_=Abort;due_=now+100'000;return;
        }
        if(result==8){due_=now+20'000;return;}
        if(result){error_=result;Cleanup(now);return;}
        if(stage_==Startup){stage_=WaitInitialized;due_=now;return;}
        if(stage_==Issue){stage_=ReadResult;due_=now+20'000;return;}
        // A discovery transaction can return the stock152byte activation
        // record instead of a tag command response. Retain its UID and issue
        // GET_VERSION again with discovery disabled before reading pages.
        if(stage_==ReadResult&&part_==0&&!discovered_&&n>=155&&Be16(p+1)==152){
            const auto* activation=p+3;
            if(activation[2]!=2||activation[3]!=0||activation[6]!=7){error_=Unsupported;Cleanup(now);return;}
            std::copy_n(activation+7,7,uid_.begin());haveUid_=discovered_=true;stage_=Issue;due_=now;return;
        }
        if(stage_!=ReadResult||n<3||Be16(p+1)!=Expected()||n<3+Expected()){error_=Unsupported;Cleanup(now);return;}
        const auto* data=p+3;
        if(part_==0){
            constexpr std::array<std::uint8_t,8> version{0,4,4,2,1,0,0x11,3};
            if(!std::equal(version.begin(),version.end(),data)){error_=Unsupported;Cleanup(now);return;}
            discovered_=true;
        }else if(part_>=1&&part_<=5)std::copy_n(data,Expected(),tag_.begin()+(part_-1)*128);
        else{
            const auto& t=tag_;
            if(!std::equal(t.begin(),t.begin()+16,data)||t[0]!=4||t[3]!=(0x88^t[0]^t[1]^t[2])||t[8]!=(t[4]^t[5]^t[6]^t[7])){error_=Unsupported;Cleanup(now);return;}
            if(haveUid_)for(unsigned i=0;i<7;++i)if(uid_[i]!=t[i<3?i:i+1]){error_=Unsupported;Cleanup(now);return;}
            valid_=true;stage_=Shutdown;deadline_=now+3'000'000;due_=now;return;
        }
        ++part_;stage_=Issue;due_=now;
    }
    bool Take(std::array<std::uint8_t,532>& out){if(stage_!=Off||!complete_||error_)return false;out=tag_;complete_=false;return true;}
    bool Stop(std::uint64_t now){valid_=complete_=false;error_=NotReady;if(stage_==Abort||stage_==Drain||stage_==Shutdown)return waiting_;if(stage_==Off)return false;if(waiting_){cancelAfterReply_=true;deadline_=now+3'000'000;return true;}Cleanup(now);return false;}
    void Cancel(){stage_=Off;waiting_=valid_=complete_=cancelAfterReply_=false;}
    bool Active()const{return stage_!=Off;}
    unsigned Error()const{return error_;}
private:
    unsigned Expected()const{return part_==0?8:part_<=4?128:part_==5?20:16;}
    void Cleanup(std::uint64_t now){stage_=Abort;waiting_=valid_=complete_=cancelAfterReply_=false;due_=now;deadline_=now+3'000'000;}
    Stage stage_=Off;unsigned part_{},error_{};bool waiting_{},valid_{},complete_{},initialized_{},cancelAfterReply_{},discovered_{},haveUid_{};
    std::uint64_t deadline_{},due_{},inputStamp_{};std::array<std::uint8_t,532> tag_{};std::array<std::uint8_t,7> uid_{};
};
}
