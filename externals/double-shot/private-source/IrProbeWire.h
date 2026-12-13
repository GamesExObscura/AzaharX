// SPDX-License-Identifier: MIT
// Independent read-only probe, using devkitPro/wut nsysccr/irda.h wire definitions.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
namespace doubleshot::ir_probe {
constexpr unsigned Capability=8,RequestBit=0x80000000u;
inline unsigned Be16(const std::uint8_t* p){return (unsigned(p[0])<<8)|p[1];}
inline void Be16(std::uint8_t* p,unsigned n){p[0]=std::uint8_t(n>>8);p[1]=std::uint8_t(n);}
inline unsigned Le32(const std::uint8_t* p){return unsigned(p[0])|(unsigned(p[1])<<8)|(unsigned(p[2])<<16)|(unsigned(p[3])<<24);}
inline void Le16(std::uint8_t* p,unsigned n){p[0]=std::uint8_t(n);p[1]=std::uint8_t(n>>8);}
inline bool Request(const std::uint8_t* p,unsigned n){
    if(!p||!n)return false;
    if(p[0]==2||p[0]==3)return n==1;
    // Probe only: 115200 bps, 0 application bytes (+ 5-byte header + CRC),
    // any-peer mode. No application packet, figure write, TV or raw UART access.
    return p[0]==0&&n==8&&Be16(p+1)>=100&&Be16(p+1)<=1000&&p[3]==0&&Be16(p+4)==6&&p[6]==0&&p[7]==2;
}
inline bool Control(const std::uint8_t* p,unsigned n){
    return p&&n>=9&&n<=16&&p[0]==1&&p[1]==3&&!p[2]&&!p[3]&&Le32(p+4)&&Request(p+8,n-8);
}
inline unsigned Query(std::uint8_t* out,unsigned seq,const std::uint8_t* data,unsigned n){
    if(!Request(data,n))return 0;std::memset(out,0,20);Le16(out+4,n+12);Le16(out+6,seq);
    out[8]=0x7e;out[9]=1;out[13]=0x40;out[14]=5;out[15]=0x11;Be16(out+18,n);std::memcpy(out+20,data,n);return n+20;
}
class Probe {
public:
    bool Begin(std::uint64_t now){if(stage_)return false;stage_=1;waiting_=false;done_=false;result_=0;due_=now;deadline_=now+4500000;return true;}
    template<class Send> void Poll(std::uint64_t now,Send&& send){
        if(!stage_)return;
        if(now>=deadline_){result_=0xff01;if(stage_==3){stage_=0;waiting_=false;done_=true;return;}
            stage_=3;waiting_=false;deadline_=now+1500000;}
        if(waiting_||now<due_)return;
        std::array<std::uint8_t,8> data{};unsigned n=1;
        if(stage_==1){Be16(data.data()+1,500);Be16(data.data()+4,6);data[7]=2;n=8;}
        else data[0]=stage_==2?2:3;
        if(send(data.data(),n)){waiting_=true;due_=now+100000;}
    }
    void Reply(unsigned transport,const std::uint8_t* p,unsigned n,std::uint64_t now){
        if(!stage_||!waiting_)return;waiting_=false;
        if(stage_==3){if(transport&&!result_)result_=transport;stage_=0;done_=true;return;}
        if(transport||!n){result_=transport?transport:0xff03;stage_=3;due_=now;return;}
        if(p[0]){result_=p[0];stage_=3;due_=now;return;}
        if(stage_==2){
            // A zero-result receive has a size and a bounded packet/CRC. It is
            // diagnostic data, never accepted as a character or a connected peer.
            if(n<3||Be16(p+1)>517||3+Be16(p+1)>n)result_=0xff02;
            stage_=3;due_=now;
        }else{stage_=2;due_=now+100000;}
    }
    bool Active()const{return stage_!=0;}
    bool Take(unsigned& result){if(!done_)return false;done_=false;result=result_;return true;}
    void Cancel(){stage_=0;waiting_=done_=false;}
private:
    unsigned stage_{},result_{};bool waiting_{},done_{};std::uint64_t due_{},deadline_{};
};
}
