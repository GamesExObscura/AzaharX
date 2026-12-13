// SPDX-License-Identifier: MIT
#pragma once
#include "CameraAnnexB.h"
#include <array>
namespace doubleshot::camera {
// Camera-specific wire profile from console/GamePad captures documented in
// ben4shot/drc f1d663f3 docs/gamepad/camara.md. No implementation is imported.
struct StockOptions {bool valid{},idr{};unsigned rows{},rate=99;};
inline StockOptions ReadStockOptions(std::span<const std::uint8_t> bytes){
    StockOptions out;if(bytes.size()!=8)return out;
    for(unsigned i=0;i<8;){const auto op=bytes[i++];if(!op)break;
        if(op==0x80)out.idr=true;
        else if(op==0x83||op==0x84){}
        else if(op==0x81||op==0x82||op==0x85){
            if(i==8)return {};const auto arg=bytes[i++];
            if(op==0x82)out.rate=arg;else if(op==0x85)out.rows=arg;
        }else return {};
    }
    out.valid=out.rows==30&&out.rate==2;return out;
}
class StockFramer {
public:
    void Reset(){started_=havePacket_=false;number_=0;last_=0;}
    void Packet(unsigned sequence){
        if(havePacket_&&sequence!=next_)started_=false;
        havePacket_=true;next_=(sequence+1)&1023;
    }
    std::vector<std::uint8_t> Frame(std::span<const std::uint8_t> vcl,std::span<const unsigned> ends,
        std::span<const std::uint8_t> extended,std::uint64_t now){
        const auto options=ReadStockOptions(extended);
        if(!options.valid||ends.size()!=1||ends[0]!=vcl.size()||vcl.size()<2||vcl.size()>MaxCoded-64){started_=false;return {};}
        if(last_&&(now<last_||now-last_>750000))started_=false;
        last_=now;
        if(options.idr){started_=true;number_=0;}else{if(!started_)return {};number_=(number_+1)&255;}
        std::vector<std::uint8_t> out;out.reserve(vcl.size()+64);
        const auto prefix=[&]{out.insert(out.end(),{0,0,0,1});};
        if(options.idr){
            prefix();out.insert(out.end(),{0x67,0x64,0x00,0x20,0xac,0x2b,0x40,0x50,0x1e,0xc8});
            prefix();out.insert(out.end(),{0x68,0xee,0x06,0x0c,0xe8});
        }
        prefix();const auto header=options.idr?0x25b804ffu:(0x21e003ffu|(number_<<13));
        for(int shift=24;shift>=0;shift-=8)out.push_back(std::uint8_t(header>>shift));
        unsigned zeros=0;
        for(auto byte:vcl){
            if(zeros>=2&&byte<=3){out.push_back(3);zeros=0;}
            out.push_back(byte);zeros=byte?0:zeros+1;
            if(out.size()>MaxCoded){started_=false;return {};}
        }
        return out;
    }
private:
    bool started_{},havePacket_{};unsigned number_{},next_{};std::uint64_t last_{};
};
}
