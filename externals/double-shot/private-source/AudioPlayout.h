// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
namespace doubleshot::device {
// 24 kHz stereo PCM, one 240-frame block per 10 ms. Buffer short host/USB
// bursts, keep latency bounded, and ramp joins after a discontinuity.
class AudioPlayout {
public:
    static constexpr unsigned BlockBytes=960,Blocks=10,Prime=3;
    using Block=std::array<std::uint8_t,BlockBytes>;
    // Field .11's 20ms initial reserve starved once, then its existing 30ms
    // recovery reserve ran for the rest of the title. Use that reserve from start.
    void LowLatency(bool value){prime_=Prime;limit_=value?6:Blocks;}
    void Push(std::span<const std::uint8_t> bytes){
        if(bytes.size()%4)throw std::runtime_error("Incomplete stereo PCM frame");
        for(unsigned i=0;i<bytes.size();i+=4){
            if(count_+4>limit_*BlockBytes){head_=(head_+BlockBytes)%ring_.size();count_-=BlockBytes;++drops_;fade_=true;}
            for(unsigned b=0;b<4;++b)ring_[(head_+count_++)%ring_.size()]=bytes[i+b];
        }
    }
    bool Take(std::uint64_t now,Block& out){
        if(!primed_){if(count_<prime_*BlockBytes)return false;primed_=true;due_=now;fade_=true;}
        if(now<due_)return false;
        if(count_<BlockBytes){
            out.fill(0);
            for(unsigned i=0;i<32;++i)for(unsigned c=0;c<2;++c)Put(out,i,c,last_[c]*int(31-i)/32);
            // Discard the incomplete old tail; the next start uses fresh audio.
            head_=count_=0;last_={};primed_=false;fade_=true;++underruns_;return true;
        }
        for(unsigned i=0;i<BlockBytes;++i)out[i]=ring_[(head_+i)%ring_.size()];
        head_=(head_+BlockBytes)%ring_.size();count_-=BlockBytes;
        if(fade_){for(unsigned i=0;i<32;++i)for(unsigned c=0;c<2;++c){
            const auto sample=Get(out,i,c);Put(out,i,c,(last_[c]*int(31-i)+sample*int(i+1))/32);
        }fade_=false;}
        for(unsigned c=0;c<2;++c)last_[c]=Get(out,239,c);
        due_+=10'000;if(now>due_+20'000)due_=now;return true;
    }
    void Reset(){head_=count_=0;due_=0;primed_=false;fade_=true;last_={};}
    unsigned Drops()const{return drops_;}unsigned Underruns()const{return underruns_;}
    unsigned QueuedBytes()const{return unsigned(count_);}
    std::uint64_t NextDue()const{return primed_?due_:0;}
private:
    static int Get(const Block& b,unsigned i,unsigned c){const auto p=i*4+c*2;return std::int16_t(unsigned(b[p])|(unsigned(b[p+1])<<8));}
    static void Put(Block& b,unsigned i,unsigned c,int value){const auto p=i*4+c*2;const auto v=std::uint16_t(std::int16_t(value));b[p]=std::uint8_t(v);b[p+1]=std::uint8_t(v>>8);}
    std::array<std::uint8_t,BlockBytes*Blocks> ring_{};
    std::size_t head_{},count_{};std::uint64_t due_{};
    bool primed_{},fade_{true};std::array<int,2> last_{};unsigned drops_{},underruns_{},prime_{Prime},limit_{Blocks};
};
}
