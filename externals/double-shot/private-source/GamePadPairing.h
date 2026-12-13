// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>
namespace doubleshot::pairing {
// A ready report from the previous association must never complete a new pair.
class Session {
public:
    void Requested(unsigned code) { code_=code&255; requested_=true; confirmed_=complete_=false; }
    void Observe(bool pairing,unsigned code,bool ready) {
        if(pairing&&code<256&&(!requested_||code==code_)){
            code_=code;confirmed_=true;
        }
        if(confirmed_&&!pairing&&ready)complete_=true;
    }
    bool HasSymbols()const{return confirmed_;}
    bool Complete()const{return complete_;}
    bool Requested()const{return requested_;}
    unsigned Code()const{return code_;}
    std::array<unsigned,4> Symbols()const{return {(code_>>6)&3,(code_>>4)&3,(code_>>2)&3,code_&3};}
private:
    unsigned code_{};bool requested_{},confirmed_{},complete_{};
};
}
