// SPDX-License-Identifier: MIT
#pragma once
#include "RawNfcScan.h"
#include "PhysicalNfcPolicy.h"
namespace doubleshot::accessory {
// A physical save is acknowledged only after all532 bytes match and shutdown
// succeeds. A removed tag may leave a partial update; never claim atomicity.
class RawNfcWrite {
    enum Stage{Off,Preflight,Startup,WaitInitialized,Issue,ReadResult,Shutdown,Abort,Drain};
    enum Action{Discover,Identity,Authenticate,Page,Verify};
public:
    bool Begin(const physical_nfc::Tag& before,const physical_nfc::Tag& after,std::uint64_t now,bool sameDataCheck=false){
        if(Active()||!physical_nfc::Update(before,after))return false;
        before_=before;after_=after;stage_=Preflight;action_=Discover;waiting_=done_=verified_=initialized_=cancelAfterReply_=false;
        error_=written_=index_=0;count_=0;inputStamp_=0;deadline_=now+45'000'000;due_=now;
        // Commit encrypted content first, data HMAC next, header/counter last.
        const auto add=[&](unsigned p){if(!std::equal(before_.begin()+p*4,before_.begin()+p*4+4,after_.begin()+p*4))pages_[count_++]=p;};
        for(unsigned p=5;p<=129;++p)if(physical_nfc::WritablePage(p)&&!(p>=32&&p<=39))add(p);
        for(unsigned p=32;p<=39;++p)add(p);add(4);
        // Diagnostic-only request: exercise authentication/WRITE with the
        // original page contents. Normal game saves never set this option.
        if(sameDataCheck){if(before_!=after_){stage_=Off;return false;}pages_[0]=4;count_=1;}
        scan_.Begin(now);return true;
    }
    void Input(unsigned flags,std::uint64_t stamp){initialized_=(flags&2)!=0;inputStamp_=stamp;scan_.Input(flags,stamp);}
    template<class Send>void Poll(std::uint64_t now,Send&& send){
        if(stage_==Off)return;
        if(stage_==Preflight){
            scan_.Poll(now,send);physical_nfc::Tag current{};
            if(scan_.Take(current)){
                if(current!=before_){Fail(Unsupported,now);return;}
                if(!count_){stage_=Off;done_=true;return;}
                stage_=Startup;initialized_=false;inputStamp_=0;due_=now;
            }else if(!scan_.Active()){stage_=Off;done_=true;error_=scan_.Error()?scan_.Error():NotReady;}
            return;
        }
        if(now>=deadline_){
            if(stage_==Abort||stage_==Drain||stage_==Shutdown){stage_=Off;done_=true;error_=Timeout;return;}
            Fail(Timeout,now);
        }
        if(stage_==WaitInitialized){
            if(!initialized_||!inputStamp_||now<inputStamp_||now-inputStamp_>100'000)return;
            stage_=Issue;due_=now;
        }
        if(waiting_||now<due_)return;
        std::array<std::uint8_t,524> request{};unsigned n=1;bool extended=false;
        if(stage_==Startup){request[0]=0;request[1]=1;n=2;}
        else if(stage_==Issue){
            extended=true;n=unsigned(request.size());request[0]=0x0a;request[1]=action_==Discover;
            PutBe16(request.data()+2,1000);
            // NTAG215 WRITE returns a four-bit ACK (10 ms maximum response
            // time). A 500 ms receive window needlessly delays every page on
            // the stock GamePad bridge and exhausts a full-save deadline.
            // Allow 50 ms for WRITE; retain 500 ms for reads/authentication.
            const unsigned rfTimeout=action_==Page?50:500;
            request[6]=std::uint8_t(rfTimeout>>8);request[7]=std::uint8_t(rfTimeout);
            unsigned command=1,response=8;
            if(action_==Discover)request[12]=0x60;
            else if(action_==Identity){command=2;response=16;request[12]=0x30;}
            else if(action_==Authenticate){command=5;response=2;request[12]=0x1b;const auto pwd=physical_nfc::Password(before_);std::copy(pwd.begin(),pwd.end(),request.begin()+13);}
            else if(action_==Page){command=6;response=1;request[12]=0xa2;request[13]=std::uint8_t(pages_[index_]);std::copy_n(after_.begin()+pages_[index_]*4,4,request.begin()+14);}
            else{command=3;request[12]=0x3a;request[13]=std::uint8_t(index_*32);request[14]=std::uint8_t(std::min(index_*32+31,132u));response=index_<4?128:20;}
            PutBe16(request.data()+8,command);PutBe16(request.data()+10,response);
        }else if(stage_==ReadResult||stage_==Drain){extended=true;request[0]=0x0b;}
        else request[0]=stage_==Abort?5:6;
        if(send(extended,request.data(),n)){waiting_=true;due_=now+20'000;}
    }
    void Reply(unsigned transport,const std::uint8_t* p,unsigned n,std::uint64_t now){
        if(stage_==Preflight){scan_.Reply(transport,p,n,now);return;}
        if(stage_==Off||!waiting_)return;waiting_=false;
        if(cancelAfterReply_){cancelAfterReply_=false;Fail(NotReady,now);return;}
        const unsigned result=transport?transport:!p||!n?unsigned(NotReady):p[0];
        if(stage_==Abort){stage_=Drain;due_=now;return;}
        if(stage_==Drain){if(result==8){due_=now+20'000;return;}stage_=Shutdown;due_=now;return;}
        if(stage_==Shutdown){if(!result){stage_=Off;done_=true;if(!verified_&&!error_)error_=NotReady;return;}if(!error_)error_=result;stage_=Abort;due_=now+100'000;return;}
        if(result==8){due_=now+20'000;return;}
        if(result){Fail(result,now);return;}
        if(stage_==Startup){stage_=WaitInitialized;return;}
        if(stage_==Issue){stage_=ReadResult;due_=now+20'000;return;}
        if(stage_!=ReadResult||n<3){Fail(Unsupported,now);return;}
        const unsigned bytes=Be16(p+1);if(n<3+bytes){Fail(Unsupported,now);return;}
        const auto* data=p+3;
        if(action_==Discover){
            // Discovery may return its activation record before GET_VERSION.
            if(bytes==152){
                if(data[2]!=2||data[3]||data[6]!=7){Fail(Unsupported,now);return;}
                for(unsigned i=0;i<7;++i)if(data[7+i]!=before_[i<3?i:i+1]){Fail(Unsupported,now);return;}
            }else{constexpr std::array<std::uint8_t,8> version{0,4,4,2,1,0,0x11,3};if(bytes!=8||!std::equal(version.begin(),version.end(),data)){Fail(Unsupported,now);return;}}
            action_=Identity;
        }else if(action_==Identity){
            if(bytes!=16||!std::equal(before_.begin(),before_.begin()+16,data)){Fail(Unsupported,now);return;}action_=Authenticate;
        }else if(action_==Authenticate){if(bytes!=2){Fail(Unsupported,now);return;}action_=Page;index_=0;}
        else if(action_==Page){
            if(bytes!=1||(data[0]&15)!=10){Fail(Unsupported,now);return;}
            ++written_;if(++index_==count_){action_=Verify;index_=0;}
        }else{
            const unsigned expected=index_<4?128:20;
            if(bytes!=expected||!std::equal(after_.begin()+index_*128,after_.begin()+index_*128+expected,data)){Fail(Unsupported,now);return;}
            if(++index_==5){verified_=true;stage_=Shutdown;deadline_=now+3'000'000;due_=now;return;}
        }
        stage_=Issue;due_=now;
    }
    bool Take(unsigned& error,unsigned& pages){if(stage_!=Off||!done_)return false;done_=false;error=error_;pages=written_;return true;}
    bool Active()const{return stage_!=Off;}
    unsigned WrittenPages()const{return written_;}
    unsigned TotalPages()const{return count_;}
    bool BeginUnchangedStress(const physical_nfc::Tag& tag,std::uint64_t now){
        if(!Begin(tag,tag,now,true))return false;
        count_=0;
        for(unsigned p=5;p<=129;++p)if(physical_nfc::WritablePage(p)&&!(p>=32&&p<=39))pages_[count_++]=p;
        for(unsigned p=32;p<=39;++p)pages_[count_++]=p;pages_[count_++]=4;
        return true;
    }
    void Cancel(){scan_.Cancel();stage_=Off;waiting_=done_=verified_=false;error_=NotReady;}
    bool Stop(std::uint64_t now){
        if(stage_==Preflight)return scan_.Stop(now);
        if(stage_==Off)return false;
        if(waiting_){cancelAfterReply_=true;deadline_=now+3'000'000;return true;}
        Fail(NotReady,now);return false;
    }
private:
    void Fail(unsigned error,std::uint64_t now){error_=error;verified_=false;stage_=Abort;waiting_=cancelAfterReply_=false;deadline_=now+3'000'000;due_=now;}
    RawNfcScan scan_;physical_nfc::Tag before_{},after_{};std::array<unsigned,107> pages_{};
    Stage stage_=Off;Action action_=Discover;unsigned error_{},written_{},count_{},index_{};
    bool waiting_{},done_{},verified_{},initialized_{},cancelAfterReply_{};std::uint64_t inputStamp_{},deadline_{},due_{};
};
}
