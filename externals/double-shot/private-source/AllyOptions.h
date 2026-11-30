// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <cstdint>
#include <istream>
#include <ostream>
#include <string>

namespace gamepad::ally {
struct Options {
    bool home{},microphone{},camera{};
    bool operator==(const Options&) const = default;
    static bool Read(std::istream& input,Options& options) {
        std::string name,extra;
        unsigned version{},flags{};
        if(!(input>>name>>version>>flags) || name!="DoubleShot-options" || version!=1 || flags>7 ||
           (input>>extra)) return false;
        options={bool(flags&1),bool(flags&2),bool(flags&4)};
        return true;
    }
    void Write(std::ostream& output) const {
        output<<"DoubleShot-options 1 "<<(unsigned(home)|(unsigned(microphone)<<1)|(unsigned(camera)<<2))<<'\n';
    }
};
class CameraRetry {
public:
    bool Ready(std::uint64_t now) const {return now>=due_;}
    void Failed(std::uint64_t now) {due_=now+delay_;delay_=std::min<std::uint64_t>(delay_*2,5000000);}
    void Reset() {due_=0;delay_=1000000;}
private:
    std::uint64_t due_{},delay_{1000000};
};
}
