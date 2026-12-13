// SPDX-License-Identifier: MIT
// Independently implemented wire layouts; reference revisions are in ACCESSORY-NOTES.txt.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace doubleshot::accessory {
constexpr unsigned Protocol=4, ControlRecord=9, FragmentRecord=0x18;
constexpr unsigned CapMic=1,CapCameraEncoded=2,CapNfcRead=4,CapIrTransport=8,CapCameraStartup=16;
constexpr unsigned FragmentHeader=12,FragmentData=224,MaxMessage=2048,MaxControl=80;
enum class Op:std::uint8_t {Capture=1,Nfc=2,Ir=3,IrLease=4};
enum class Kind:std::uint8_t {Rpc=1,Mic=2,Camera=3};
constexpr std::uint16_t Unsupported=0xff02,Timeout=0xff01,NotReady=0xff03,Busy=0xff04;
inline unsigned Le16(const std::uint8_t* p){return unsigned(p[0])|(unsigned(p[1])<<8);}
inline unsigned Be16(const std::uint8_t* p){return (unsigned(p[0])<<8)|p[1];}
inline std::uint32_t Le32(const std::uint8_t* p){return Le16(p)|(std::uint32_t(Le16(p+2))<<16);}
inline void Put16(std::uint8_t* p,unsigned v){p[0]=std::uint8_t(v);p[1]=std::uint8_t(v>>8);}
inline void PutBe16(std::uint8_t* p,unsigned v){p[0]=std::uint8_t(v>>8);p[1]=std::uint8_t(v);}
inline void Put32(std::uint8_t* p,std::uint32_t v){Put16(p,v);Put16(p+2,v>>16);}
inline bool ReadOnlyNfc(const std::uint8_t* p,std::size_t n){
    if(!p||!n)return false;
    switch(p[0]){
    case 0:return n==2&&p[1]<=1;
    case 4:case 5:case 6:case 0x15:return n==1;
    case 0x0c:return n==2&&p[1]==0;
    case 0x14:
        if(n!=64||!p[29]||p[29]>4||p[38]!=0)return false;
        {const auto timeout=(std::uint32_t(p[25])<<24)|(std::uint32_t(p[26])<<16)|(unsigned(p[27])<<8)|p[28];
        if(!Be16(p+1)||Be16(p+1)>5000||!timeout||timeout>5000)return false;}
        {unsigned pages=0;for(unsigned i=0;i<p[29];++i){
            if(p[30+2*i]>p[31+2*i]||p[31+2*i]>0x86)return false;
            pages+=1+p[31+2*i]-p[30+2*i];
        }if(pages>232)return false;}
        for(unsigned i=39;i<64;++i)if(p[i])return false;
        return true;
    default:return false;
    }
}
inline bool ControlValid(const std::uint8_t* p,std::size_t n){
    if(!p||n<8||n>MaxControl||p[0]!=1||p[2]||p[3]||!Le32(p+4))return false;
    switch(Op(p[1])){
    case Op::Capture:return n==9&&!(p[8]&~3u);
    case Op::Nfc:return ReadOnlyNfc(p+8,n-8);
    // A complete stock IRCOM connect/send profile is not documented yet.
    case Op::Ir:return n==9&&(p[8]==2||p[8]==3);
    default:return false;
    }
}
inline unsigned Control(std::uint8_t* out,Op op,std::uint32_t id,const std::uint8_t* data,unsigned size){
    if(size+8>MaxControl||!id)return 0;
    std::memset(out,0,8);out[0]=1;out[1]=std::uint8_t(op);Put32(out+4,id);
    if(size)std::memcpy(out+8,data,size);
    return ControlValid(out,size+8)?size+8:0;
}
inline unsigned GenericQuery(std::uint8_t* out,unsigned seq,unsigned service,unsigned method,const std::uint8_t* data,unsigned size){
    if(size>1024||service!=5||method!=0x10||!ReadOnlyNfc(data,size))return 0;
    std::memset(out,0,20);Put16(out+4,size+12);Put16(out+6,seq);
    out[8]=0x7e;out[9]=1;out[13]=0x40;out[14]=std::uint8_t(service);out[15]=std::uint8_t(method);
    PutBe16(out+18,size);if(size)std::memcpy(out+20,data,size);return size+20;
}
inline bool GenericReply(const std::uint8_t* p,unsigned n,unsigned seq,unsigned service,unsigned method){
    return p&&n>=20&&n<=1044&&Le16(p)==2&&Le16(p+2)==0&&Le16(p+4)==n-8&&Le16(p+6)==seq&&
        p[8]==0x7e&&p[9]==1&&!p[10]&&!p[11]&&!p[12]&&p[13]==9&&p[14]==service&&p[15]==method&&Be16(p+18)==n-20;
}
inline void CaptureSettings(std::uint8_t* uvc,unsigned mask){
    uvc[4]=(mask&1)!=0;uvc[5]=0;uvc[12]=0x3e;uvc[13]=0x80;
    // Camera fields require a stateful open-pulse/reply sequence. Firmware's
    // camera_control::Startup owns them; they are not boolean enable fields.
}
inline bool MicrophonePacket(const std::uint8_t* p,unsigned n,unsigned& seq){
    if(!p||n!=520||p[0]>>5!=6||!(p[0]&0x10)||(p[0]&4)||Be16(p+2)!=512)return false;
    seq=((unsigned(p[0])&3)<<8)|p[1];return true;
}
struct VideoHeader {unsigned seq{},size{},offset{};bool begin{},end{},chunk{};std::uint32_t stamp{};};
inline bool CameraPacket(const std::uint8_t* p,unsigned n,VideoHeader& out){
    if(!p||n<16||(p[0]&0xfc)!=0xf0||!(p[2]&8))return false;
    out.seq=((unsigned(p[0])&3)<<8)|p[1];out.size=((unsigned(p[2])&7)<<8)|p[3];out.offset=16;
    out.begin=(p[2]&0x40)!=0;out.end=(p[2]&0x10)!=0;out.chunk=(p[2]&0x20)!=0;
    out.stamp=(std::uint32_t(p[4])<<24)|(std::uint32_t(p[5])<<16)|(unsigned(p[6])<<8)|p[7];
    return out.size&&out.size<=MaxMessage-16&&n==out.offset+out.size&&(!out.end||out.chunk);
}
inline unsigned Fragment(std::uint8_t* out,Kind kind,std::uint32_t id,const std::uint8_t* data,unsigned total,unsigned offset){
    if(!id||!total||total>MaxMessage||offset>=total)return 0;
    const auto n=std::min(FragmentData,total-offset);
    out[0]=1;out[1]=std::uint8_t(kind);out[2]=out[3]=0;Put32(out+4,id);Put16(out+8,total);Put16(out+10,offset);
    std::memcpy(out+FragmentHeader,data+offset,n);return FragmentHeader+n;
}
struct Message {std::array<std::uint8_t,MaxMessage> data{};unsigned size{};std::uint32_t id{};};
class Assembly {
public:
    bool Feed(const std::uint8_t* p,unsigned n,std::uint64_t now,Message& out){
        if(!p||n<FragmentHeader||n>FragmentHeader+FragmentData||p[0]!=1||p[1]<1||p[1]>3||p[2]||p[3])return false;
        const auto total=Le16(p+8),offset=Le16(p+10),bytes=n-FragmentHeader;const auto id=Le32(p+4);
        auto& slot=slots_[p[1]-1];
        if(!id||!total||total>MaxMessage||offset+bytes>total||!bytes)return false;
        if(!offset){slot.id=id;slot.size=total;slot.next=0;slot.at=now;}
        const auto lifetime=p[1]==1?1'500'000u:100'000u;
        if(slot.id!=id||slot.size!=total||slot.next!=offset||now<slot.at||now-slot.at>lifetime){slot.next=slot.size=0;return false;}
        std::memcpy(slot.data.data()+offset,p+FragmentHeader,bytes);slot.next+=bytes;
        if(slot.next!=total)return false;
        out.id=id;out.size=total;std::copy_n(slot.data.begin(),total,out.data.begin());slot.next=slot.size=0;return true;
    }
    void Reset(){slots_={};}
private:
    struct Slot{std::array<std::uint8_t,MaxMessage> data{};unsigned size{},next{};std::uint32_t id{};std::uint64_t at{};};
    std::array<Slot,3> slots_{};
};
class CameraAssembly {
public:
    template<class F> bool Feed(const std::uint8_t* p,unsigned n,std::uint64_t now,F&& complete){
        VideoHeader h;if(!CameraPacket(p,n,h)){Reset();return false;}
        if(h.begin){size_=chunks_=0;active_=true;stamp_=h.stamp;next_=h.seq;started_=now;}
        if(!active_||h.seq!=next_||h.stamp!=stamp_||now<started_||now-started_>300'000||size_+h.size>data_.size()){
            Reset();return false;
        }
        std::copy_n(p+h.offset,h.size,data_.begin()+size_);size_+=h.size;next_=(h.seq+1)&1023;
        if(h.chunk){if(chunks_==lengths_.size()){Reset();return false;}lengths_[chunks_++]=size_;}
        if(h.end){complete(data_.data(),size_,lengths_.data(),chunks_,stamp_);Reset();return true;}
        return false;
    }
    void Reset(){active_=false;size_=chunks_=0;}
private:
    std::array<std::uint8_t,65536> data_{};std::array<unsigned,16> lengths_{};
    unsigned size_{},chunks_{},next_{};std::uint32_t stamp_{};std::uint64_t started_{};bool active_{};
};
inline bool AmiiboRead(const std::uint8_t* p,unsigned n,std::array<std::uint8_t,540>& tag){
    if(!p||n!=1008||p[0]||p[2]!=2||p[3]||p[4]!=7||p[39]!=1||p[40]!=0||p[41]!=0x86)return false;
    const auto* data=p+48;
    if(data[3]!=(0x88^data[0]^data[1]^data[2])||data[8]!=(data[4]^data[5]^data[6]^data[7]))return false;
    for(unsigned i=0;i<7;++i)if(p[5+i]!=data[i<3?i:i+1])return false;
    std::copy_n(data,tag.size(),tag.begin());return true;
}
inline std::array<std::uint8_t,64> ReadStart(){
    std::array<std::uint8_t,64> p{};p[0]=0x14;PutBe16(p.data()+1,3000);p[27]=0x0b;p[28]=0xb8;
    p[29]=1;p[30]=0;p[31]=0x86;return p;
}
}
