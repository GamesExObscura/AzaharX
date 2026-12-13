// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace doubleshot::device {
class PhysicalNeutral {
public:
    static int Axis(unsigned raw){
        double value=std::clamp((int(raw)-2050)/1150.0,-1.0,1.0);
        constexpr double dead=0.045;
        if(std::abs(value)<=dead)return 0;
        value=std::copysign((std::abs(value)-dead)/(1-dead),value);
        return std::clamp(int(std::lround(value*32767)),-32768,32767);
    }
    void Apply(const std::array<double,3>& accel,std::array<double,3>& gyro,std::uint64_t stamp){
        if(last_&&stamp<last_)Reset();
        // Calibrate once per connection (or explicit motion re-enable). Relearning
        // during play mistakes a slow constant yaw for zero-rate sensor bias.
        if(!ready_ && stamp!=last_){
            last_=stamp;double magnitude=0,maxGyro=0,change=0;
            for(unsigned i=0;i<3;++i){magnitude+=accel[i]*accel[i];maxGyro=std::max(maxGyro,std::abs(gyro[i]));change=std::max(change,std::abs(accel[i]-anchor_[i]));}
            const bool quiet=magnitude>0.88&&magnitude<1.12&&maxGyro<0.06;
            if(!quiet){start_=0;count_=0;sum_={};}
            else if(!start_||change>0.01){start_=stamp;anchor_=accel;first_=gyro;sum_=gyro;count_=1;}
            else{
                bool stable=true;for(unsigned i=0;i<3;++i)stable&=std::abs(gyro[i]-first_[i])<0.004;
                if(!stable){start_=0;count_=0;sum_={};}
                else{
                    ++count_;for(unsigned i=0;i<3;++i)sum_[i]+=gyro[i];
                    if(stamp-start_>=1'500'000 && count_>=120){for(unsigned i=0;i<3;++i)bias_[i]=sum_[i]/count_;ready_=true;}
                }
            }
        }
        last_=stamp;
        for(unsigned i=0;i<3;++i){gyro[i]-=bias_[i];if(std::abs(gyro[i])<0.002)gyro[i]=0;}
    }
    void Reset(){last_=start_=0;count_=0;ready_=false;sum_=bias_=anchor_=first_={};}
    bool Ready()const{return ready_;}const auto& Bias()const{return bias_;}
private:
    std::uint64_t last_{},start_{};unsigned count_{};bool ready_{};
    std::array<double,3> anchor_{},first_{},sum_{},bias_{};
};
}
