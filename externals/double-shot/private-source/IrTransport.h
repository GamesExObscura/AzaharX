// SPDX-License-Identifier: MIT
// Independently implemented stock GamePad IRCOM wire bounds. References:
// devkitPro/wut nsysccr/irda.h; kuribo64.net/wup input report at 0x51.
#pragma once
#include <cstdint>
#include <cstddef>
#include <algorithm>
namespace doubleshot::ir_transport {
constexpr unsigned Capability=0x400,MaxRequest=520,MaxReply=520;
constexpr unsigned HasData=1,Connected=2;
inline unsigned Be16(const std::uint8_t* p){return (unsigned(p[0])<<8)|p[1];}
inline void Be16(std::uint8_t* p,unsigned n){p[0]=std::uint8_t(n>>8);p[1]=std::uint8_t(n);}
inline std::uint8_t Crc(const std::uint8_t* p,unsigned n){
    std::uint8_t c=0;while(n--){c^=*p++;for(unsigned i=0;i<8;++i)c=std::uint8_t((c<<1)^((c&0x80)?7:0));}return c;
}
inline bool Frame(const std::uint8_t* p,unsigned n,bool placeholderCrc=false){
    if(!p||n<4||p[0]!=0xa5)return false;
    const auto header=(p[2]&0x40)?4u:3u;if(n<header+1)return false;
    const auto size=(p[2]&0x40)?((unsigned(p[2]&63)<<8)|p[3]):unsigned(p[2]&63);
    return n==header+size+1&&n<=517&&((placeholderCrc&&p[n-1]==0)||Crc(p,n-1)==p[n-1]);
}
inline bool Request(const std::uint8_t* p,unsigned n){
    if(!p||!n||n>MaxRequest)return false;
    if(p[0]==0)return n==8&&Be16(p+1)>0&&Be16(p+1)<=5000&&p[3]<=15&&Be16(p+4)>=4&&Be16(p+4)<=517&&p[7]<=2;
    if(p[0]==2||p[0]==3)return n==1;
    if(p[0]!=1||n<7)return false;
    const auto bytes=Be16(p+1);
    if(bytes>517||3+bytes>n||!Frame(p+3,bytes,true))return false;
    // Native libirc sends its entire 520-byte scratch buffer. Accept that
    // shape only with zero padding, as well as an exact variable-size request.
    if(n!=3+bytes&&n!=MaxRequest)return false;
    for(unsigned i=3+bytes;i<n;++i)if(p[i])return false;
    return true;
}
inline bool Reply(unsigned command,const std::uint8_t* p,unsigned n){
    if(!p||!n||n>MaxReply)return false;
    if(p[0])return n==1||(command==2&&n>=3);
    if(command!=2)return n==1;
    return n>=3&&Be16(p+1)<=517&&3+Be16(p+1)<=n;
}
}
