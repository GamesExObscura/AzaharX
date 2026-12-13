// SPDX-License-Identifier: MIT
#pragma once
#include "DeviceProtocol.h"
#include <cstring>
namespace doubleshot::camera_check {
inline std::array<std::uint8_t,29> CaptureRecord(unsigned id,unsigned mask){
    std::array<std::uint8_t,9> body{};body[0]=1;body[1]=1;
    const auto put=[](std::uint8_t* p,unsigned value){for(unsigned i=0;i<4;++i)p[i]=std::uint8_t(value>>(8*i));};
    put(body.data()+4,id);body[8]=std::uint8_t(mask&3);
    std::array<std::uint8_t,29> wire{};
    // PC -> C5 is TVU1. C5 -> PC is TVB1 and is receive-only here.
    std::memcpy(wire.data(),"TVU1",4);wire[4]=9;
    put(wire.data()+8,id);put(wire.data()+12,9);
    put(wire.data()+16,device::Crc(body));
    std::copy(body.begin(),body.end(),wire.begin()+20);return wire;
}
}
