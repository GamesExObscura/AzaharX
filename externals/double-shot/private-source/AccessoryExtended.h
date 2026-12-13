// SPDX-License-Identifier: MIT
// Bounded extensions to the existing read-only NFC/stock IRCOM bridge.
#pragma once
#include "AccessoryWire.h"
#include "IrTransport.h"
#include "PhysicalNfcPolicy.h"
namespace doubleshot::accessory {
// 10 is the accepted fragmented-video record; 11 is country configuration.
constexpr unsigned ExtendedControlRecord=12,MaxExtendedControl=532,CapNfcRawRead=0x200;
constexpr unsigned MaxRpcReply=1024;
constexpr unsigned CapNfcRawWrite=0x800;
inline std::uint64_t RpcTimeoutUs(Op op,const std::uint8_t* p,unsigned n){
    unsigned milliseconds=1500;
    if(op==Op::Ir&&n==8&&p[0]==0)milliseconds=std::max(milliseconds,Be16(p+1)+500);
    if(op==Op::Nfc&&n==524&&p[0]==0x0a){
        const unsigned command=(std::uint32_t(p[4])<<24)|(std::uint32_t(p[5])<<16)|(unsigned(p[6])<<8)|p[7];
        milliseconds=std::max(milliseconds,(p[1]?Be16(p+2):0)+command+500);
    }
    if(op==Op::Nfc&&n==64&&p[0]==0x14){
        const unsigned command=(std::uint32_t(p[25])<<24)|(std::uint32_t(p[26])<<16)|(unsigned(p[27])<<8)|p[28];
        milliseconds=std::max(milliseconds,Be16(p+1)+command+500);
    }
    return std::uint64_t(std::min(milliseconds,10500u))*1000;
}
inline bool RawNfcRead(const std::uint8_t* p,unsigned n){
    if(!p||!n)return false;
    if(p[0]==0x0b)return n==1;
    if(p[0]!=0x0a||n!=524||p[1]>1)return false;
    const unsigned discovery=Be16(p+2);
    const std::uint32_t timeout=(std::uint32_t(p[4])<<24)|(std::uint32_t(p[5])<<16)|(unsigned(p[6])<<8)|p[7];
    const auto command=Be16(p+8),response=Be16(p+10);
    if(discovery>5000||!timeout||timeout>5000||!command||command>3||!response||response>512)return false;
    // Only standard NTAG read operations. No writes, passwords, lock/config
    // changes, arbitrary raw commands or unknown RF protocols are accepted.
    bool valid=false;
    if(p[12]==0x60)valid=command==1&&response==8;
    else if(p[12]==0x30)valid=command==2&&p[13]<=0x81&&response==16;
    else if(p[12]==0x3a)valid=command==3&&p[13]<=p[14]&&p[14]<=0x84&&response==4u*(1+p[14]-p[13]);
    if(!valid)return false;
    for(unsigned i=12+command;i<n;++i)if(p[i])return false;
    return true;
}
inline bool ExtendedRequest(Op op,const std::uint8_t* p,unsigned n){
    if(op==Op::Nfc){
        if(RawNfcRead(p,n))return true;
        if(!p||n!=524||p[0]!=0x0a||p[1]||Be16(p+2)>5000)return false;
        const std::uint32_t timeout=(std::uint32_t(p[4])<<24)|(std::uint32_t(p[5])<<16)|(unsigned(p[6])<<8)|p[7];
        if(!timeout||timeout>5000)return false;
        const unsigned command=Be16(p+8),response=Be16(p+10);
        const bool auth=p[12]==0x1b&&command==5&&response==2;
        const bool write=p[12]==0xa2&&command==6&&response==1&&physical_nfc::WritablePage(p[13]);
        if(!auth&&!write)return false;
        for(unsigned i=12+command;i<n;++i)if(p[i])return false;
        return true;
    }
    return op==Op::Ir?ir_transport::Request(p,n):op==Op::IrLease?p&&n==1&&p[0]<=1:false;
}
inline bool ExtendedControlValid(const std::uint8_t* p,unsigned n){
    return p&&n>=9&&n<=MaxExtendedControl&&p[0]==1&&!p[2]&&!p[3]&&Le32(p+4)&&ExtendedRequest(Op(p[1]),p+8,n-8);
}
inline unsigned ExtendedControl(std::uint8_t* out,Op op,std::uint32_t id,const std::uint8_t* data,unsigned n){
    if(!id||n+8>MaxExtendedControl||!ExtendedRequest(op,data,n))return 0;
    std::memset(out,0,8);out[0]=1;out[1]=std::uint8_t(op);Put32(out+4,id);std::memcpy(out+8,data,n);return n+8;
}
inline unsigned ExtendedQuery(std::uint8_t* out,unsigned seq,Op op,const std::uint8_t* data,unsigned n){
    if(op==Op::IrLease||!ExtendedRequest(op,data,n))return 0;
    std::memset(out,0,20);Put16(out+4,n+12);Put16(out+6,seq);out[8]=0x7e;out[9]=1;out[13]=0x40;out[14]=5;out[15]=op==Op::Ir?0x11:0x10;
    PutBe16(out+18,n);std::memcpy(out+20,data,n);return n+20;
}
}
