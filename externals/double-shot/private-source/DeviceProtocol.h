// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>
#include <utility>

namespace doubleshot::device {
struct Record { unsigned type{},sequence{}; std::vector<std::uint8_t> payload; };
constexpr std::uint32_t Read32(const std::uint8_t* p) {
    return std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24);
}
constexpr std::uint32_t Crc(std::span<const std::uint8_t> bytes) {
    auto crc=0xffffffffu;
    for(auto b:bytes) { crc^=b;for(unsigned i=0;i<8;++i) crc=(crc>>1)^(0xedb88320u& (0u-(crc&1))); }
    return ~crc;
}
class Decoder {
public:
    template<class F> void Feed(std::span<const std::uint8_t> bytes,F&& accept) {
        Feed(bytes,std::forward<F>(accept),[](std::span<const std::uint8_t>){});
    }
    template<class F,class N> void Feed(std::span<const std::uint8_t> bytes,F&& accept,N&& noise) {
        if(bytes.size()>8192 || data_.size()+bytes.size()>16384) { data_.clear(); ++errors; return; }
        data_.insert(data_.end(),bytes.begin(),bytes.end());
        constexpr std::array<std::uint8_t,4> magic{'T','V','B','1'};
        while(data_.size()>=4) {
            const auto start=std::search(data_.begin(),data_.end(),magic.begin(),magic.end());
            if(start==data_.end()) { if(data_.size()>3){noise(std::span(data_).first(data_.size()-3));data_.erase(data_.begin(),data_.end()-3);}return; }
            noise(std::span(data_).first(std::size_t(start-data_.begin())));
            data_.erase(data_.begin(),start);
            if(data_.size()<20) return;
            const auto length=Read32(data_.data()+12);
            if(length>576 || data_[5] || data_[6] || data_[7]) { data_.erase(data_.begin());++errors;continue; }
            if(data_.size()<20+length) return;
            const auto body=std::span(data_).subspan(20,length);
            if(Crc(body)!=Read32(data_.data()+16)) {data_.erase(data_.begin());++errors;continue;}
            Record r{data_[4],Read32(data_.data()+8),{body.begin(),body.end()}};
            data_.erase(data_.begin(),data_.begin()+20+length);accept(r);
        }
    }
    unsigned errors{};
private:
    std::vector<std::uint8_t> data_;
};
// Only implement operations whose meaning is established. NFC/IR read/write
// remain unavailable until their stock-firmware request layouts are verified.
enum class Control : std::uint8_t { SensorBar=1 };
constexpr bool ValidControl(std::span<const std::uint8_t> bytes) {
    return bytes.size()==2 && bytes[0]==unsigned(Control::SensorBar) && bytes[1]<=1;
}
}
