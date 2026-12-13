// SPDX-License-Identifier: MIT
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace doubleshot::local_frame {
constexpr unsigned Width=864,Height=480,Bytes=Width*Height*3/2;
constexpr std::uint64_t LeaseUs=500000,MaxFrameAgeUs=100000;
using Token=std::array<std::uint8_t,16>;
inline std::uint64_t Now(){
    LARGE_INTEGER t{},f{};QueryPerformanceCounter(&t);QueryPerformanceFrequency(&f);
    return std::uint64_t(t.QuadPart/f.QuadPart)*1000000+std::uint64_t(t.QuadPart%f.QuadPart)*1000000/f.QuadPart;
}
inline std::wstring Name(const Token& token){
    if(std::ranges::all_of(token,[](auto v){return v==0;}))return {};
    std::wstring name=L"Local\\DoubleShotRaw-1-";constexpr wchar_t hex[]=L"0123456789abcdef";
    for(auto v:token){name+=hex[v>>4];name+=hex[v&15];}return name;
}
struct Shared {
    std::uint32_t magic{},version{},size{},stop{};
    std::uint64_t readerHeartbeat{},writerHeartbeat{},sequence{},consumed{},captured{};
    std::uint32_t width{},height{},bytes{},replaced{};
    std::array<std::uint8_t,Bytes> i420{};
};
static_assert(sizeof(Shared)<1024*1024);
class Channel {
public:
    ~Channel(){Close();}
    Channel()=default;Channel(const Channel&)=delete;Channel& operator=(const Channel&)=delete;
    bool Open(const Token& token,bool owner){
        Close();const auto name=Name(token);if(name.empty())return false;
        mutex_=owner?CreateMutexW(nullptr,FALSE,(name+L"-lock").c_str()):OpenMutexW(SYNCHRONIZE|MUTEX_MODIFY_STATE,FALSE,(name+L"-lock").c_str());
        if(!mutex_||(owner&&GetLastError()==ERROR_ALREADY_EXISTS)){Close();return false;}
        mapping_=owner?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),name.c_str()):OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,name.c_str());
        if(!mapping_||(owner&&GetLastError()==ERROR_ALREADY_EXISTS)){Close();return false;}
        shared_=static_cast<Shared*>(MapViewOfFile(mapping_,FILE_MAP_ALL_ACCESS,0,0,sizeof(Shared)));
        if(!shared_){Close();return false;}
        owner_=owner;
        bool layout=false;const bool valid=With([&](Shared& s){
            if(owner){std::memset(&s,0,sizeof(s));s.magic=0x31525344;s.version=1;s.size=sizeof(s);s.readerHeartbeat=Now();}
            layout=s.magic==0x31525344&&s.version==1&&s.size==sizeof(Shared);
        },20);
        if(!valid||!layout){Close();return false;}initialized_=true;return true;
    }
    template<class F> bool With(F&& fn,DWORD timeout=1){
        if(!shared_)return false;const auto result=WaitForSingleObject(mutex_,timeout);
        if(result!=WAIT_OBJECT_0){if(result==WAIT_ABANDONED){fault_=true;shared_->stop=1;ReleaseMutex(mutex_);}else if(result==WAIT_FAILED)fault_=true;return false;}
        if(initialized_&&(shared_->magic!=0x31525344||shared_->version!=1||shared_->size!=sizeof(Shared))){fault_=true;shared_->stop=1;ReleaseMutex(mutex_);return false;}
        try{std::forward<F>(fn)(*shared_);}catch(...){ReleaseMutex(mutex_);throw;}
        ReleaseMutex(mutex_);return true;
    }
    bool Faulted()const{return fault_||!shared_;}
    void Close(){
        if(owner_&&shared_)With([](Shared& s){s.stop=1;},20);
        owner_=initialized_=fault_=false;
        if(shared_)UnmapViewOfFile(std::exchange(shared_,nullptr));
        if(mapping_)CloseHandle(std::exchange(mapping_,nullptr));if(mutex_)CloseHandle(std::exchange(mutex_,nullptr));
    }
private:
    HANDLE mapping_{},mutex_{};Shared* shared_{};bool owner_{},initialized_{},fault_{};
};
class Reader {
public:
    bool Start(const Token& token){sequence_=0;return channel_.Open(token,true);}
    bool Take(std::vector<std::uint8_t>& frame,std::uint64_t& stamp){
        bool have=false;
        channel_.With([&](Shared& s){
            const auto now=Now();
            s.readerHeartbeat=now;
            if(s.stop||s.sequence==sequence_||s.width!=Width||s.height!=Height||s.bytes!=Bytes||
               s.captured>now||now-s.captured>MaxFrameAgeUs)return;
            frame.assign(s.i420.begin(),s.i420.end());stamp=s.captured;sequence_=s.sequence;s.consumed=s.sequence;have=true;
        });return have;
    }
    void Stop(){channel_.Close();sequence_=0;}
private:
    Channel channel_;std::uint64_t sequence_{};
};
class Writer {
public:
    bool Start(const Token& token){heartbeat_=0;return channel_.Open(token,false)&&Alive();}
    bool Alive(){
        bool alive=false;
        const bool read=channel_.With([&](Shared& s){const auto now=Now();alive=!s.stop&&s.readerHeartbeat&&s.readerHeartbeat<=now&&now-s.readerHeartbeat<LeaseUs;
            heartbeat_=alive?s.readerHeartbeat:0;});
        const auto now=Now();
        return read?alive:!channel_.Faulted()&&heartbeat_&&heartbeat_<=now&&now-heartbeat_<LeaseUs;
    }
    bool Push(std::span<const std::uint8_t> frame,std::uint64_t stamp){
        if(frame.size()!=Bytes)return false;bool written=false;
        channel_.With([&](Shared& s){
            const auto now=Now();
            if(s.stop||s.readerHeartbeat>now||now-s.readerHeartbeat>=LeaseUs||stamp>now||now-stamp>MaxFrameAgeUs)return;
            if(s.sequence!=s.consumed)++s.replaced;
            std::copy(frame.begin(),frame.end(),s.i420.begin());s.width=Width;s.height=Height;s.bytes=Bytes;
            s.captured=stamp;s.writerHeartbeat=now;++s.sequence;written=true;
        });return written;
    }
private:
    Channel channel_;std::uint64_t heartbeat_{};
};
inline std::vector<std::uint32_t> Bgra(std::span<const std::uint8_t> i420){
    if(i420.size()!=Bytes)return {};
    // The source is limited-range BT.601, already gamma-corrected at scanout.
    constexpr unsigned visible=854;std::vector<std::uint32_t> rgb(visible*Height);
    const auto clamp=[](int v){return std::uint32_t(std::clamp(v,0,255));};
    for(unsigned y=0;y<Height;++y)for(unsigned x=0;x<visible;++x){
        const auto uv=(y/2)*(Width/2)+x/2;
        const int c=std::max(0,int(i420[y*Width+x])-16),u=int(i420[Width*Height+uv])-128,v=int(i420[Width*Height*5/4+uv])-128;
        rgb[y*visible+x]=0xff000000u|(clamp((298*c+409*v+128)>>8)<<16)|
            (clamp((298*c-100*u-208*v+128)>>8)<<8)|clamp((298*c+516*u+128)>>8);
    }return rgb;
}
}
