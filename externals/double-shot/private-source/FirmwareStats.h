// SPDX-License-Identifier: MIT
#pragma once
#include <span>
#include <string>
#include <cstdint>
namespace doubleshot::device {
// Accept only numeric firmware performance lines outside framed input/media.
class FirmwareStats {
public:
    template<class F> void Feed(std::span<const std::uint8_t> bytes,F accept){
        for(auto b:bytes){
            if(b=='\n'){
                for(const char* prefix:{"PC_AUDIO_STATS:","PC_PIPELINE_STATS:","PC_ACK_STATS:","PC_VIDEO_STATS:","PC_TX_PRESSURE:","PC_TX_RESULT:","PC_TX_FAILURE:","PC_GAMEPAD_LINK:"}){
                    const auto begin=line_.find(prefix);if(begin==std::string::npos)continue;
                    auto text=line_.substr(begin);const auto escape=text.find('\x1b');if(escape!=std::string::npos)text.resize(escape);
                    if(text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_=: .+-") == std::string::npos)accept(text);
                }
                line_.clear();
            }else if(b!='\r'){
                if((b>=32&&b<=126)||b==27){if(line_.size()<512)line_+=char(b);else line_.clear();}
                else line_.clear();
            }
        }
    }
private:std::string line_;
};
}
