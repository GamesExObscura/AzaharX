// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>
namespace doubleshot::camera {
constexpr unsigned MaxCoded=65536,Width=320,Height=240,FrameBytes=Width*Height*3/2;
struct BitReader {
    std::vector<std::uint8_t> data;unsigned at{};bool valid{true};
    explicit BitReader(std::span<const std::uint8_t> escaped){
        unsigned zeros=0;for(auto v:escaped){if(zeros==2&&v==3){zeros=0;continue;}data.push_back(v);zeros=v?0:zeros+1;}
    }
    unsigned Bits(unsigned count){
        if(count>32||at+count>data.size()*8){valid=false;return 0;}unsigned out=0;
        while(count--){out=(out<<1)|((data[at/8]>>(7-at%8))&1);++at;}return out;
    }
    unsigned Ue(){unsigned zeros=0;while(valid&&!Bits(1)){if(++zeros>16){valid=false;return 0;}}
        return valid?((1u<<zeros)-1)+Bits(zeros):0;}
};
struct Description {bool valid{},sps{},pps{},idr{},vcl{};unsigned width{},height{},nals{};};
inline bool Sps(std::span<const std::uint8_t> bytes,unsigned& width,unsigned& height){
    if(bytes.size()<5||bytes.size()>4096)return false;BitReader b(bytes.subspan(1));
    const auto profile=b.Bits(8);b.Bits(8);b.Bits(8);if(b.Ue()>31)return false;
    if(profile==100){if(b.Ue()!=1||b.Ue()!=0||b.Ue()!=0)return false;b.Bits(1);if(b.Bits(1))return false;}
    else if(profile!=66&&profile!=77)return false;
    if(b.Ue()>12)return false;const auto poc=b.Ue();
    if(poc==0){if(b.Ue()>12)return false;}
    else if(poc==1){b.Bits(1);b.Ue();b.Ue();const auto cycle=b.Ue();if(cycle>255)return false;for(unsigned i=0;i<cycle;++i)b.Ue();}
    else if(poc!=2)return false;
    if(b.Ue()>16)return false;b.Bits(1);const auto mbw=b.Ue()+1,mbh=b.Ue()+1;
    if(mbw>40||mbh>30||!b.Bits(1))return false;b.Bits(1);
    unsigned left=0,right=0,top=0,bottom=0;if(b.Bits(1)){left=b.Ue();right=b.Ue();top=b.Ue();bottom=b.Ue();}
    if(!b.valid||(left+right)*2>=mbw*16||(top+bottom)*2>=mbh*16)return false;
    width=mbw*16-(left+right)*2;height=mbh*16-(top+bottom)*2;
    return width>=16&&height>=16&&width<=640&&height<=480&&!(width&1)&&!(height&1)&&width*3==height*4;
}
inline Description Inspect(std::span<const std::uint8_t> bytes){
    Description out;if(bytes.empty()||bytes.size()>MaxCoded)return out;
    const auto prefix=[&](unsigned at){
        if(at+3<=bytes.size()&&!bytes[at]&&!bytes[at+1]&&bytes[at+2]==1)return 3u;
        if(at+4<=bytes.size()&&!bytes[at]&&!bytes[at+1]&&!bytes[at+2]&&bytes[at+3]==1)return 4u;
        return 0u;
    };
    unsigned at=0;while(at<bytes.size()){
        const auto size=prefix(at);if(!size||++out.nals>32)return {};
        const auto begin=at+size;at=begin;while(at<bytes.size()&&!prefix(at))++at;
        if(begin==at||(bytes[begin]&0x80))return {};
        const auto type=bytes[begin]&31;
        if(type==7){if(out.sps||!Sps(bytes.subspan(begin,at-begin),out.width,out.height))return {};out.sps=true;}
        else if(type==8){if(at-begin<2)return {};out.pps=true;}
        else if(type==1||type==5){out.vcl=true;out.idr|=type==5;}
        else if(type!=6&&type!=9&&type!=12)return {};
    }out.valid=out.nals!=0;return out;
}
}
