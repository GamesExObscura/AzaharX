// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "LinkAmiibo.h"
#include "LinkDimensionsLights.h"

namespace gamepad::link_amiibo {
template<class Portal> bool VerifyDimensionsPortal(Portal& portal) {
    std::array<std::array<std::uint8_t,180>,7> tags{};
    std::array<std::array<std::uint8_t,180>,7> saved{};
    std::array<unsigned,7> writes{};
    for (unsigned i=0;i<7;++i) {
        tags[i][0]=4; tags[i][1]=static_cast<std::uint8_t>(i+1);
        if (!portal.PlaceRemoteFigure(static_cast<std::uint8_t>(i),tags[i],
            [&,i](std::span<const std::uint8_t> bytes) {
                if (bytes[1]!=i+1) return false;
                std::ranges::copy(bytes,saved[i].begin()); ++writes[i];
                return true;
            })) return false;
    }
    if (portal.MoveRemoteFigure(0,1) || portal.MoveRemoteFigure(7,0) || portal.MoveRemoteFigure(0,7) ||
        portal.MoveRemoteFigure(0,0) || portal.PlaceRemoteFigure(6,tags[0]) ||
        portal.PlaceRemoteFigure(7,tags[0]) || portal.PlaceRemoteFigure(0,std::span(tags[0]).first(2))) return false;
    std::array<std::uint8_t,32> reply{};
    std::array<std::uint8_t,4> value{19,20,21,22};
    portal.WriteBlock(1,16,value,reply,1);
    if (reply[3] || saved[0][64]!=19 || writes[0]!=1) return false;
    if (!portal.PlaceRemoteFigure(6,{}) || !portal.MoveRemoteFigure(0,6)) return false;
    reply={}; portal.QueryBlock(7,16,reply,2);
    if (reply[4]!=19 || reply[7]!=22) return false;
    value[0]=27;
    portal.WriteBlock(7,16,value,reply,3);
    if (reply[3] || saved[0][64]!=27 || writes[0]!=2) return false;
    // The source slot is now independent; clearing it must not detach the moved writer.
    if (!portal.PlaceRemoteFigure(0,{}) || !portal.MoveRemoteFigure(6,0)) return false;
    value[0]=31; portal.WriteBlock(1,16,value,reply,4);
    if (reply[3] || saved[0][64]!=31 || writes[0]!=3) return false;
    for (unsigned i=1;i<6;++i) {
        reply={}; portal.QueryBlock(static_cast<std::uint8_t>(i+1),0,reply,5);
        if (reply[5]!=i+1 || writes[i]) return false;
    }
    if (!portal.PlaceRemoteFigure(0,{}) || portal.MoveRemoteFigure(0,6)) return false;
    std::array<std::uint8_t,32> command{0x55,6,0xc0,1,2,17,33,65};
    portal.SendCommand(command);
    const auto ack=portal.GetStatus();
    const auto colors=PortalLights.Snapshot(0);
    if (ack[0]!=0x55 || ack[2]!=1 || !(colors[0]&2) || colors[4]!=17 || colors[5]!=33 || colors[6]!=65) return false;
    PortalLights.Reset();
    return VerifyDimensionsLights();
}
}
