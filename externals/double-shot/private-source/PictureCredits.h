// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>
namespace doubleshot::device {
// Protocol 6 credits are cumulative. Keep at most two pictures resident,
// including the picture currently arriving over USB. With one older allocation
// anywhere in the C5's 64-KiB ring, one of its two free spans must fit the new
// allocation when 2*new + old <= capacity. This avoids blocking the fragment
// receiver (and the audio bypass) on ring fragmentation, even with a late ACK.
class PictureCredits {
public:
    static constexpr unsigned Capacity=65536;
    void Retire(std::int64_t completed){
        while(count_&&pictures_[0].sequence<=completed){pictures_[0]=pictures_[1];--count_;}
    }
    bool CanSend(unsigned bytes,unsigned limit=2)const{
        if(!bytes||bytes>Capacity||count_>=2||count_>=limit)return false;
        return !count_||2ull*bytes+pictures_[0].bytes<=Capacity;
    }
    void Sent(std::uint32_t sequence,unsigned bytes){
        if(!CanSend(bytes))throw std::logic_error("GamePad picture credit overflow");
        pictures_[count_++]={sequence,bytes};
        if(count_>peak_)peak_=count_;
    }
    void Reset(){count_=0;}
    void CancelNewest(std::uint32_t sequence){if(count_&&pictures_[count_-1].sequence==sequence)--count_;}
    unsigned Count()const{return count_;}
    unsigned Peak()const{return peak_;}
private:
    struct Picture{std::int64_t sequence{};unsigned bytes{};};
    std::array<Picture,2> pictures_{};unsigned count_{},peak_{};
};
}
