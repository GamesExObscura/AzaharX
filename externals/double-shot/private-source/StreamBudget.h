// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace doubleshot::device {
// Keep native pixel detail and a readable quality floor. Bounded queues already
// provide backpressure; a second, variable capture clock creates avoidable
// judder. Estimate quality from actual transfer service, never credit wait.
class StreamBudget {
public:
    unsigned Qp()const{return qp_;}
    unsigned DetailStep()const{return 1;}
    std::uint64_t FramePeriod()const{return 16683;}
    void Observe(unsigned bytes,std::uint64_t transportUs,std::uint64_t now){
        if(bytes<1000){
            if(!quietSince_)quietSince_=now;
            if(now>=quietSince_+500'000){if(qp_>30)--qp_;quietSince_=now;}
            return; // duplicate/static pictures do not measure throughput
        }
        const double rate=double(bytes)/double(std::max<std::uint64_t>(transportUs,500));
        bytesPerUs_=bytesPerUs_?std::min(bytesPerUs_*1.03,0.8*bytesPerUs_+0.2*rate):rate;
        const auto target=std::clamp<unsigned>(unsigned(bytesPerUs_*25'000),3000,14000);
        if(bytes>target||transportUs>32'000){
            qp_=std::min(34u,qp_+1);quietSince_=0;
        }else{
            if(!quietSince_)quietSince_=now;
            if(now>=quietSince_+500'000){if(qp_>30)--qp_;quietSince_=now;}
        }
    }
private:
    unsigned qp_{30};double bytesPerUs_{};std::uint64_t quietSince_{};
};
}
