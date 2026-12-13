// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
namespace doubleshot::physical_nfc {
constexpr unsigned TagBytes=532;
using Tag=std::array<std::uint8_t,TagBytes>;
inline bool WritablePage(unsigned page){return (page>=4&&page<=12)||(page>=32&&page<=129);}
template<class Bytes>inline bool ValidTag(const Bytes& tag){
    return tag.size()==TagBytes&&tag[0]==4&&tag[3]==(0x88^tag[0]^tag[1]^tag[2])&&
        tag[8]==(tag[4]^tag[5]^tag[6]^tag[7]);
}
template<class Before,class After>inline bool Update(const Before& before,const After& after){
    if(!ValidTag(before)||!ValidTag(after))return false;
    for(unsigned i=0;i<TagBytes;++i)if(!WritablePage(i/4)&&before[i]!=after[i])return false;
    return true;
}
inline std::array<std::uint8_t,4> Password(const Tag& t){
    // NTAG215 interoperability password diversified from its seven-byte UID.
    // This does not supply or replace amiibo encryption/signing keys.
    return {std::uint8_t(0xaa^t[1]^t[4]),std::uint8_t(0x55^t[2]^t[5]),
            std::uint8_t(0xaa^t[4]^t[6]),std::uint8_t(0x55^t[5]^t[7])};
}
}
