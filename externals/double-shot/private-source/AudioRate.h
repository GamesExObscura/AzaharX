// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <vector>
#include <span>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <stdexcept>

namespace doubleshot::device {
// Double Shot supplies 48 kHz stereo; the reviewed Toffee firmware consumes
// 240 stereo frames every 10 ms (24 kHz). Filter before decimating, not playback retiming.
class AudioRate {
public:
    AudioRate(){
        constexpr double pi=3.14159265358979323846,cutoff=10800.0/48000.0;
        double total=0;
        for(unsigned i=0;i<Taps;++i){
            const int n=int(i)-int(Taps/2);
            coefficients_[i]=(n?std::sin(2*pi*cutoff*n)/(pi*n):2*cutoff)*(0.54-0.46*std::cos(2*pi*i/(Taps-1)));
            total+=coefficients_[i];
        }
        for(auto& c:coefficients_)c/=total;
    }
    std::vector<std::uint8_t> Convert(std::span<const std::uint8_t> source){
        if(source.size()%4)throw std::runtime_error("PCM must contain complete stereo frames");
        std::vector<std::uint8_t> out;out.reserve((source.size()+4)/2);
        for(unsigned i=0;i<source.size();i+=4){
            for(unsigned c=0;c<2;++c)history_[c][position_]=std::int16_t(unsigned(source[i+2*c])|(unsigned(source[i+2*c+1])<<8));
            position_=(position_+1)%Taps;
            if(phase_){
                for(unsigned c=0;c<2;++c){
                    double sum=0;for(unsigned k=0;k<Taps;++k)sum+=coefficients_[k]*history_[c][(position_+Taps-1-k)%Taps];
                    const auto sample=std::uint16_t(std::int16_t(std::clamp(std::lround(sum),-32768L,32767L)));
                    out.push_back(std::uint8_t(sample));out.push_back(std::uint8_t(sample>>8));
                }
            }
            phase_=!phase_;
        }
        return out;
    }
    void Reset(){history_={};position_=0;phase_=false;}
private:
    static constexpr unsigned Taps=63;
    std::array<double,Taps> coefficients_{};
    std::array<std::array<double,Taps>,2> history_{};
    unsigned position_{};bool phase_{};
};
}
