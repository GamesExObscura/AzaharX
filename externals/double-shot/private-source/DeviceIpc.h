// SPDX-License-Identifier: MIT
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <stdexcept>
#include <span>
#include <utility>

namespace doubleshot::device {
constexpr unsigned Width=864, Height=480, Pixels=Width*Height;
constexpr unsigned I420Bytes=Pixels*3/2;
constexpr unsigned AudioBytes=4096, AudioSlots=6;
enum class State : std::uint32_t { Waiting, PortOpen, Pairing, Ready, Streaming, Lost, Fault, Simulated };
enum Capability : std::uint32_t { Video=1, Speakers=2, Input=4, Touch=8, Motion=16,
    Rumble=32, SensorBar=64, PhysicalNfc=128, Infrared=256, Microphone=512, Camera=1024, CameraEncoded=2048, IrReadOnlyProbe=4096, AdapterIdentified=8192, CountryConfig=16384, NativeIr=32768, PhysicalNfcWrite=65536 };
struct AudioSlot { std::uint32_t bytes{}, reserved{}; std::uint64_t stamp{}; std::array<std::uint8_t,AudioBytes> data{}; };
// Pointer-free ABI. Access is serialized by the named mutex, not compiler atomics.
struct Shared {
    std::uint32_t magic{}, version{}, size{}, stop{};
    State state{};
    std::uint32_t capabilities{}, pairingCode{0xffffffffu}, inputSequence{};
    std::uint64_t workerHeartbeat{}, inputStamp{}, frameStamp{}, frameSequence{};
    std::uint32_t frameWidth{}, frameHeight{}, rumble{}, rumbleStrength{50};
    std::uint32_t audioRead{}, audioWrite{}, audioDrops{}, frameReplaced{};
    std::uint32_t frameConsumed{}, wireFrames{}, wireAudio{}, reserved{}; // IR pending bit / request ID / result; layout unchanged.
    std::array<std::uint8_t,128> input{};
    std::array<char,256> status{};
    std::array<AudioSlot,AudioSlots> audio{};
    std::array<std::uint32_t,Pixels> pixels{};
    std::uint32_t captureMask{},nfcRequest{},nfcResult{},nfcError{},micRead{},micWrite{},micDrops{};
    std::uint32_t cameraBytes{},cameraChunks{},cameraSequence{};
    std::uint64_t cameraStamp{};
    std::array<AudioSlot,6> microphone{};
    std::array<std::uint8_t,540> physicalTag{};
    std::array<unsigned,16> cameraEnds{};
    std::array<std::uint8_t,65536> cameraCoded{};
    std::uint32_t pairRequest{},pairHandled{},newPairCode{};
    std::uint32_t frameFormat{}; // 0 = BGRA, 1 = native 864x480 I420 in pixels storage.
    std::uint32_t nfcCancelRequest{},nfcCancelled{};
    std::uint32_t countryCode{},countryConfigured{},countryRequest{},newCountryCode{},countryResult{},countryError{},countryRestarting{};
    std::uint64_t countryStamp{};
    std::uint32_t audioActive{},audioEpoch{}; // Explicit producer lifetime; idle menu silence is intentional.
    std::uint32_t nfcBytes{}; // Exact readable length; never invent password/PACK bytes.
    std::uint32_t irRequest{},irResult{},irError{},irBytes{},irReplyBytes{},irLease{};
    std::array<std::uint8_t,520> irCommand{},irReply{};
    std::uint32_t nfcWriteRequest{},nfcWriteResult{},nfcWriteError{},nfcWritePages{},nfcWriteCancel{};
    std::array<std::uint8_t,532> nfcWriteBefore{},nfcWriteAfter{};
};
static_assert(sizeof(State)==4);
static_assert(offsetof(Shared,input)==112);
class Ipc {
public:
    ~Ipc() { Close(); }
    Ipc()=default;
    Ipc(const Ipc&)=delete;
    Ipc& operator=(const Ipc&)=delete;
    bool Open(const std::wstring& name,bool create) {
        Close();
        if(name.size()<10 || name.size()>100 || !name.starts_with(L"Local\\DoubleShotDevice-")) return false;
        mutex_=create?CreateMutexW(nullptr,FALSE,(name+L"-lock").c_str()):OpenMutexW(SYNCHRONIZE|MUTEX_MODIFY_STATE,FALSE,(name+L"-lock").c_str());
        if(!mutex_) return false;
        mapping_=create?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),name.c_str()):
            OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,name.c_str());
        if(!mapping_) { Close(); return false; }
        const auto existed=GetLastError()==ERROR_ALREADY_EXISTS;
        if(create && existed) { Close(); return false; }
        shared_=static_cast<Shared*>(MapViewOfFile(mapping_,FILE_MAP_ALL_ACCESS,0,0,sizeof(Shared)));
        if(!shared_) { Close(); return false; }
        if(create) {
            std::memset(shared_,0,sizeof(Shared));
            shared_->magic=0x31534444; shared_->version=9; shared_->size=sizeof(Shared);
            shared_->pairingCode=0xffffffffu; shared_->rumbleStrength=50;
        } else if(shared_->magic!=0x31534444 || shared_->version!=9 || shared_->size!=sizeof(Shared)) { Close(); return false; }
        return true;
    }
    template<class F> bool With(F&& fn,DWORD timeout=0) {
        if(!shared_) return false;
        const auto result=WaitForSingleObject(mutex_,timeout);
        if(result!=WAIT_OBJECT_0) {
            if(result==WAIT_ABANDONED) { shared_->stop=1; ReleaseMutex(mutex_); }
            return false;
        }
        try { std::forward<F>(fn)(*shared_); } catch(...) { ReleaseMutex(mutex_); throw; }
        ReleaseMutex(mutex_); return true;
    }
    void Close() {
        if(shared_) UnmapViewOfFile(std::exchange(shared_,nullptr));
        if(mapping_) CloseHandle(std::exchange(mapping_,nullptr));
        if(mutex_) CloseHandle(std::exchange(mutex_,nullptr));
    }
private:
    HANDLE mapping_{},mutex_{};
    Shared* shared_{};
};
inline void Status(Shared& s,State state,const std::string& text) {
    s.state=state;
    const auto count=std::min(text.size(),s.status.size()-1);
    std::memcpy(s.status.data(),text.data(),count);s.status[count]=0;
}
inline std::uint64_t Now() {
    LARGE_INTEGER now{},frequency{}; QueryPerformanceCounter(&now);QueryPerformanceFrequency(&frequency);
    return std::uint64_t(now.QuadPart/frequency.QuadPart)*1'000'000+
        std::uint64_t(now.QuadPart%frequency.QuadPart)*1'000'000/frequency.QuadPart;
}
inline bool PushAudio(Shared& s,std::span<const std::uint8_t> pcm,std::uint64_t stamp) {
    if(pcm.empty() || pcm.size()>AudioBytes || pcm.size()%4) return false;
    if(!s.audioActive){s.audioActive=1;++s.audioEpoch;}
    if(s.audioWrite-s.audioRead>=AudioSlots) { ++s.audioRead; ++s.audioDrops; }
    auto& slot=s.audio[s.audioWrite%AudioSlots];slot.bytes=unsigned(pcm.size());slot.stamp=stamp;
    std::memcpy(slot.data.data(),pcm.data(),pcm.size());++s.audioWrite;return true;
}
inline void StopAudio(Shared& s){if(s.audioActive){s.audioActive=0;++s.audioEpoch;}s.audioRead=s.audioWrite;}
}
