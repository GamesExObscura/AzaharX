#pragma once

#include "DrhRecord.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string>

namespace gamepad::home_stream {
// One nonblocking frame slot. Neither process waits on the other or on the GPU.
struct Shared {
    enum : unsigned { Empty, Writing, Ready, Reading };
    std::atomic<unsigned> slot{}, requested{}, touch{};
    unsigned generation{};
    std::array<std::uint8_t,drh_record::PictureBytes> pixels;
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    static constexpr unsigned AudioSamples=144*2;
    struct AudioBlock {
        unsigned generation{};
        std::array<std::int16_t,AudioSamples> pcm;
    };
    std::array<AudioBlock,8> audio;
    std::atomic<unsigned> audioHead{}, audioTail{}, audioGeneration{1}, drcNonzero{};
    void WriteAudio(std::span<const std::int16_t> pcm, bool hasDRC) {
        const auto current=audioGeneration.load();
        if (!requested.load() || pcm.size()!=AudioSamples) return;
        const auto tail=audioTail.load(std::memory_order_relaxed);
        if (tail-audioHead.load(std::memory_order_acquire)>=audio.size()) return;
        auto& block=audio[tail%audio.size()];
        block.generation=current;
        std::memcpy(block.pcm.data(),pcm.data(),pcm.size_bytes());
        if (hasDRC) drcNonzero.fetch_add(1,std::memory_order_relaxed);
        audioTail.store(tail+1,std::memory_order_release);
    }
    bool ReadAudio(std::span<std::int16_t> pcm) {
        if (pcm.size()!=AudioSamples) return false;
        for (unsigned i=0;i<audio.size();++i) {
            const auto head=audioHead.load(std::memory_order_relaxed);
            if (head==audioTail.load(std::memory_order_acquire)) return false;
            const auto& block=audio[head%audio.size()];
            const bool current=requested.load() && block.generation==audioGeneration.load();
            if (current) std::memcpy(pcm.data(),block.pcm.data(),pcm.size_bytes());
            audioHead.store(head+1,std::memory_order_release);
            if (current) return true;
        }
        return false;
    }
#endif
    bool Write(std::span<const std::uint8_t> image) {
        unsigned idle=Empty;
        const auto activation=requested.load();
        if (!activation || image.size()!=pixels.size() || !slot.compare_exchange_strong(idle,Writing)) return false;
        generation=activation;
        std::memcpy(pixels.data(),image.data(),pixels.size());
        slot.store(Ready);
        return true;
    }
    bool Read(std::span<std::uint8_t> image) {
        unsigned ready=Ready;
        if (image.size()!=pixels.size() || !slot.compare_exchange_strong(ready,Reading)) return false;
        const bool current=generation && requested.load()==generation;
        if (current) std::memcpy(image.data(),pixels.data(),pixels.size());
        slot.store(Empty);
        return current;
    }
    void Request(unsigned activation) {
        if (requested.exchange(activation)==activation) return;
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
        ++audioGeneration;
#endif
        unsigned ready=Ready;
        slot.compare_exchange_strong(ready,Empty);
        if (!activation) touch.store(0);
    }
};
static_assert(std::atomic<unsigned>::is_always_lock_free);

struct Mapping {
    HANDLE handle{};
    Shared* view{};
    ~Mapping() {
        if (view) UnmapViewOfFile(view);
        if (handle) CloseHandle(handle);
    }
};
using Channel=std::shared_ptr<Mapping>;
inline std::atomic<Channel> host, applet;

inline Channel Attach(const std::wstring& session,bool create) {
    if (session.empty()) return {};
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    const auto name=session+L"-DoubleShot-v3";
#else
    const auto name=session+L"-CafePad-v1";
#endif
    auto map=std::make_shared<Mapping>();
    map->handle=create?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,static_cast<DWORD>(sizeof(Shared)),name.c_str()):
        OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,name.c_str());
    if (!map->handle || (create && GetLastError()==ERROR_ALREADY_EXISTS)) return {};
    map->view=static_cast<Shared*>(MapViewOfFile(map->handle,FILE_MAP_ALL_ACCESS,0,0,sizeof(Shared)));
    if (!map->view) return {};
    if (create) new (map->view) Shared{};
    return map;
}
inline void Route(const Channel& next,unsigned activation) {
    if (auto previous=host.exchange(next); previous && previous!=next) previous->view->Request(0);
    if (next) next->view->Request(activation);
}
inline unsigned PackTouch(unsigned x,unsigned y) { return (1u<<31)|(x<<12)|y; }
}
