// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace gamepad::link_amiibo {
// Exercises the actual portal, with synthetic tags and no game or figure files.
template<class Portal,class LocalMount>
bool VerifySkylanderSlots(Portal& portal,LocalMount local_mount) {
    using Tag=std::array<std::uint8_t,1024>;
    std::array<Tag,16> tags{};
    std::array<unsigned,16> writes{};
    for (unsigned i=0;i<16;++i) {
        tags[i][0]=static_cast<std::uint8_t>(i+1);
        tags[i][64]=static_cast<std::uint8_t>(i);
        if (!portal.PlaceRemoteSkylander(static_cast<std::uint8_t>(i),tags[i],
            [&,i](std::span<const std::uint8_t> bytes) {
                if (bytes[0]!=i+1 || bytes[64]!=i+32) return false;
                ++writes[i]; return true;
            })) return false;
    }
    if (portal.PlaceRemoteSkylander(16,tags[0]) || portal.PlaceRemoteSkylander(0,std::span(tags[0]).first(3)) ||
        portal.PlaceRemoteSkylander(15,tags[0])) return false;
    std::array<std::uint8_t,16> block{};
    std::array<std::uint8_t,32> reply{};
    for (unsigned poll=0;poll<4;++poll) (void)portal.GetStatus();
    const auto status=portal.GetStatus();
    for (unsigned i=1;i<=4;++i) if (status[i]!=0x55) return false;
    for (unsigned i=0;i<16;++i) {
        portal.QueryBlock(static_cast<std::uint8_t>(i),0,reply.data());
        if (reply[1]!=(0x10|i) || reply[3]!=i+1) return false;
        block[0]=static_cast<std::uint8_t>(i+32);
        portal.WriteBlock(static_cast<std::uint8_t>(i),4,block.data(),reply.data());
        if (reply[1]!=(0x10|i) || writes[i]!=1) return false;
    }
    // Removing one SWAP half must leave the other half and character/vehicle alive.
    if (!portal.PlaceRemoteSkylander(1,{})) return false;
    for (unsigned poll=0;poll<4;++poll) (void)portal.GetStatus();
    for (unsigned i=0;i<16;++i) {
        portal.QueryBlock(static_cast<std::uint8_t>(i),0,reply.data());
        if (i==1 ? reply[1]!=1 : reply[1]!=(0x10|i) || reply[3]!=i+1) return false;
        if (!portal.PlaceRemoteSkylander(static_cast<std::uint8_t>(i),{})) return false;
    }
    for (unsigned poll=0;poll<4;++poll) (void)portal.GetStatus();
    tags[0][0]=99;
    const auto local=local_mount(tags[0]);
    if (local>=16 || portal.PlaceRemoteSkylander(local,tags[1]) || portal.PlaceRemoteSkylander(local,{})) return false;
    portal.QueryBlock(local,0,reply.data());
    return reply[1]==(0x10|local) && reply[3]==99;
}
}
