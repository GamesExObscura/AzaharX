// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "LinkAmiibo.h"
namespace gamepad::link_amiibo {
template<class Base> bool VerifyInfinitySlots(Base& base) {
    std::array<std::array<std::uint8_t,320>,9> tags{};
    std::array<unsigned,9> writes{};
    for (unsigned i=0;i<9;++i) {
        tags[i][0]=static_cast<std::uint8_t>(i+1);
        base.LoadFigure(tags[i],nullptr,static_cast<std::uint8_t>(i),[&,i](std::span<const std::uint8_t> bytes) {
            if (bytes[0]!=i+1 || bytes[64]!=i+32) return false;
            ++writes[i]; return true;
        });
    }
    std::array<std::uint8_t,32> reply{};
    base.GetPresentFigures(1,reply);
    if (reply[1]!=19) return false;
    for (unsigned i=0;i<9;++i) if (reply[3+i*2]!=((i/3+1)*16+i) || reply[4+i*2]!=9) return false;
    for (unsigned i=0;i<9;++i) {
        std::array<std::uint8_t,16> value{}; value[0]=static_cast<std::uint8_t>(i+32);
        base.WriteBlock(static_cast<std::uint8_t>(i),1,value.data(),reply,2);
        if (reply[3] || writes[i]!=1) return false;
        base.QueryBlock(static_cast<std::uint8_t>(i),1,reply,3);
        if (reply[4]!=i+32) return false;
    }
    if (!base.RemoveFigure(4)) return false;
    base.GetPresentFigures(4,reply);
    if (reply[1]!=17) return false;
    unsigned entry=0;
    for (unsigned i=0;i<9;++i) if (i!=4) {
        if (reply[3+entry*2]!=((i/3+1)*16+i)) return false;
        ++entry;
    }
    return true;
}
}
