// SPDX-License-Identifier: MIT
#pragma once
#include "MenuGesture.h"
namespace doubleshot::device {
// Physical GamePad only. Decide on release so a menu hold never also sends HOME.
class GamePadShortcut {
public:
    static constexpr std::uint64_t HoldUs=3'000'000, InputTimeoutUs=250'000;
    MenuEvent Poll(bool home,bool tv,std::uint64_t now){
        (void)tv;
        Silence(now);last_=now;
        MenuEvent event{};
        if(home&&!home_){began_=now;fired_=false;}
        if((home||home_)&&now-began_>=HoldUs&&!fired_){event.menu=true;fired_=true;}
        if(!home&&home_)event.home=!fired_;
        home_=home;return event;
    }
    void Silence(std::uint64_t now){if(now<last_||(last_&&now-last_>InputTimeoutUs))Reset();}
    void Reset(){home_=fired_=false;last_=began_=0;}
private:
    bool home_{},fired_{};std::uint64_t last_{},began_{};
};
}
