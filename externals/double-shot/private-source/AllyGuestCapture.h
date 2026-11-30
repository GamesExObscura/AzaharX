// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gamepad::ally::capture {
constexpr std::size_t CameraWidth=640, CameraHeight=480, CameraPitch=768;
constexpr std::size_t GuestSurfaceBytes=CameraPitch*CameraHeight*3/2;

// Cafe CAM accepts a pitched luma plane followed by interleaved UV. The caller
// owns format negotiation and must validate the guest allocation before copying.
inline bool CameraSurface(std::span<const std::uint8_t> nv12,std::size_t pitch,
                          std::span<std::uint8_t> guest) {
    if (pitch<CameraWidth || pitch>4096 || nv12.size()<pitch*CameraHeight*3/2 ||
        guest.size()<GuestSurfaceBytes) return false;
    const auto plane=[&](std::size_t in,std::size_t out,std::size_t rows,std::uint8_t fill) {
        for (std::size_t i=0;i<rows;++i) {
            const auto line=guest.subspan(out+i*CameraPitch,CameraPitch);
            std::copy_n(nv12.subspan(in+i*pitch,CameraWidth).begin(),CameraWidth,line.begin());
            std::fill(line.begin()+CameraWidth,line.end(),fill);
        }
    };
    plane(0,0,CameraHeight,16);
    plane(pitch*CameraHeight,CameraPitch*CameraHeight,CameraHeight/2,128);
    return true;
}

// AX consumes 96 mono PCM16 samples every 3 ms. The owner serializes access.
// Only an active encrypted session's capture generation may provide samples.
class MicQueue {
public:
    static constexpr std::size_t Block=96, Capacity=Block*12;
    void Open(std::uint64_t generation) {
        Close();
        generation_=generation;
    }
    void Close() {
        generation_=0; read_=count_=0;
        data_.fill(0);
    }
    bool Submit(std::uint64_t generation,std::span<const std::int16_t> pcm) {
        if (!generation_ || generation!=generation_ || pcm.empty() || pcm.size()>Capacity) return false;
        if (count_+pcm.size()>Capacity) {
            const auto discard=count_+pcm.size()-Capacity;
            read_=(read_+discard)%Capacity;
            count_-=discard;
        }
        for (auto sample:pcm) {
            data_[(read_+count_)%Capacity]=sample;
            ++count_;
        }
        return true;
    }
    std::array<std::int16_t,Block> Consume() {
        std::array<std::int16_t,Block> out{};
        for (std::size_t i=0;i<std::min(count_,Block);++i) out[i]=data_[(read_+i)%Capacity];
        const auto used=std::min(count_,Block);
        read_=(read_+used)%Capacity; count_-=used;
        return out;
    }
private:
    std::array<std::int16_t,Capacity> data_{};
    std::size_t read_{},count_{};
    std::uint64_t generation_{};
};
}
