// SPDX-License-Identifier: MPL-2.0
// Envelope fields reviewed against BSD-2 libdrc and separately measured public references.
#include "MediaPackets.h"
#include <algorithm>

namespace gamepad {
namespace {
void Big32(std::uint8_t* out, std::uint32_t value) {
    for (unsigned i=0; i<4; ++i) out[i] = static_cast<std::uint8_t>(value>>(24-i*8));
}
void Little32(std::uint8_t* out, std::uint32_t value) {
    for (unsigned i=0; i<4; ++i) out[i] = static_cast<std::uint8_t>(value>>(i*8));
}
}
std::optional<std::vector<MediaDatagram>> PacketizeVideo(const DrhChunks& chunks,
    const std::optional<RadioTime>& clock, bool idr, bool initial,
    std::uint16_t& next, std::size_t maximum) {
    if (!clock || !clock->radio_epoch || !maximum || maximum > 1694 || next >= 1024) return std::nullopt;
    std::size_t total = 0, packet_count = 0;
    for (const auto chunk : chunks) {
        if (chunk.empty() || chunk.size() > 512*1024-total) return std::nullopt;
        total += chunk.size();
        packet_count += (chunk.size()+maximum-1)/maximum;
        if (packet_count > 512) return std::nullopt;
    }
    constexpr std::array<std::uint32_t,5> starts{0,3000,6000,9000,11000};
    constexpr std::array<std::uint32_t,5> deadlines{2500,5000,7500,10000,13000};
    constexpr std::array<std::uint8_t,8> idr_options{0x80,0x82,0,0x83,0x85,6,0,0};
    constexpr std::array<std::uint8_t,8> p_options{0x82,0,0x83,0x85,6,0,0,0};
    std::vector<MediaDatagram> packets;
    packets.reserve(packet_count);
    auto sequence = next;
    for (unsigned index=0; index<chunks.size(); ++index) {
        const auto chunk = chunks[index];
        for (std::size_t offset=0; offset<chunk.size();) {
            const auto length = std::min(maximum,chunk.size()-offset);
            const bool last = offset+length == chunk.size();
            MediaDatagram packet{{},clock->radio_epoch,starts[index],deadlines[index],index};
            packet.bytes.resize(16+length);
            auto* bytes = packet.bytes.data();
            bytes[0] = static_cast<std::uint8_t>(0xf0|(sequence>>8));
            bytes[1] = static_cast<std::uint8_t>(sequence);
            bytes[2] = static_cast<std::uint8_t>(0x08|(initial?0x80:0)|
                (index==0 && offset==0 ? 0x40:0)|(last?0x20:0)|
                (index==4 && last?0x10:0)|(length>>8));
            bytes[3] = static_cast<std::uint8_t>(length);
            Big32(bytes+4,clock->low_microseconds);
            const auto& options = idr ? idr_options : p_options;
            std::copy(options.begin(),options.end(),bytes+8);
            std::copy_n(chunk.data()+offset,length,bytes+16);
            packets.push_back(std::move(packet));
            sequence = static_cast<std::uint16_t>((sequence+1)&1023);
            offset += length;
        }
    }
    next = sequence;
    return packets;
}
std::optional<MediaDatagram> PacketizePadAudio(std::span<const std::int16_t> pcm,
    const std::optional<RadioTime>& clock, std::uint16_t& next, bool vibrate) {
    if (!clock || !clock->radio_epoch || (pcm.size()!=768 && pcm.size()!=832) || next>=1024) return std::nullopt;
    const auto size = pcm.size()*2;
    MediaDatagram packet{{},clock->radio_epoch,0,0,0};
    packet.bytes.resize(8+size);
    auto* bytes = packet.bytes.data();
    bytes[0] = static_cast<std::uint8_t>(0x20|(vibrate?8:0)|(next>>8));
    bytes[1] = static_cast<std::uint8_t>(next);
    bytes[2] = static_cast<std::uint8_t>(size>>8);
    bytes[3] = static_cast<std::uint8_t>(size);
    Little32(bytes+4,clock->low_microseconds);
    for (std::size_t i=0; i<pcm.size(); ++i) {
        const auto sample = static_cast<std::uint16_t>(pcm[i]);
        bytes[8+2*i] = static_cast<std::uint8_t>(sample);
        bytes[9+2*i] = static_cast<std::uint8_t>(sample>>8);
    }
    next = static_cast<std::uint16_t>((next+1)&1023);
    return packet;
}
bool RumbleLease::Set(std::uint32_t epoch, bool on, std::uint64_t now, std::uint32_t duration) {
    Reset();
    if (!epoch || (on && (!duration || duration>250000 || now>UINT64_MAX-duration))) return false;
    if (on) { epoch_=epoch; start_=now; deadline_=now+duration; }
    return true;
}
bool RumbleLease::Active(std::uint32_t epoch, std::uint64_t now) const {
    return epoch && epoch==epoch_ && now>=start_ && now<deadline_;
}
}
