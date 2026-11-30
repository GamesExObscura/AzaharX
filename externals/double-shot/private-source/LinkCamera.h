// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "AllyGuestCapture.h"
#include <atomic>
#include <mutex>

namespace gamepad::link_camera {
constexpr unsigned Width=320, Height=240, FrameBytes=Width*Height*3/2;
constexpr unsigned Chunk=8192, Chunks=(FrameBytes+Chunk-1)/Chunk;
constexpr unsigned Payload(unsigned part) { return part<Chunks?std::min(Chunk,FrameBytes-part*Chunk):0; }
constexpr std::uint64_t Interval=125000, Expiry=750000;
using Frame=std::array<std::uint8_t,FrameBytes>;
inline std::atomic_int GuestReaders{};
inline std::atomic_uint GuestCopies{},GuestBadBuffers{},FramesReceived{};

inline void PackRgb(Frame& frame,const std::uint8_t* first,std::ptrdiff_t stride,unsigned w,unsigned h) {
    const auto clamp=[](int x){return static_cast<std::uint8_t>(std::clamp(x,0,255));};
    for (unsigned y=0;y<Height;y+=2) for (unsigned x=0;x<Width;x+=2) {
        int r=0,g=0,b=0;
        for (unsigned dy=0;dy<2;++dy) for (unsigned dx=0;dx<2;++dx) {
            const auto row=first+std::ptrdiff_t((y+dy)*h/Height)*stride;
            const auto pixel=row+4*((x+dx)*w/Width);
            const int pb=pixel[0],pg=pixel[1],pr=pixel[2];
            frame[(y+dy)*Width+x+dx]=clamp(((66*pr+129*pg+25*pb+128)>>8)+16);
            r+=pr; g+=pg; b+=pb;
        }
        const auto uv=Width*Height+(y/2)*Width+x;
        frame[uv]=clamp(((-38*r-74*g+112*b+512)>>10)+128);
        frame[uv+1]=clamp(((112*r-94*g-18*b+512)>>10)+128);
    }
}

constexpr std::size_t NativeSurfaceBytes(unsigned width,unsigned height) {
    using namespace ally::capture;
    return width==CameraWidth && height==CameraHeight?GuestSurfaceBytes:0;
}

inline bool CopySurface(const Frame& frame,std::span<std::uint8_t> out,std::size_t pitch) {
    using namespace ally::capture;
    if(pitch<CameraWidth || pitch>4096 || pitch%2 || out.size()<pitch*CameraHeight*3/2) return false;
    for (unsigned y=0;y<CameraHeight;++y) {
        auto line=out.subspan(y*pitch,pitch);
        for (unsigned x=0;x<CameraWidth;++x) line[x]=frame[(y/2)*Width+x/2];
        std::fill(line.begin()+CameraWidth,line.end(),std::uint8_t{16});
    }
    for (unsigned y=0;y<CameraHeight/2;++y) {
        auto line=out.subspan((CameraHeight+y)*pitch,pitch);
        const auto* source=frame.data()+Width*Height+(y/2)*Width;
        for (unsigned x=0;x<CameraWidth;x+=2) { line[x]=source[(x/2)&~1u]; line[x+1]=source[((x/2)&~1u)+1]; }
        std::fill(line.begin()+CameraWidth,line.end(),std::uint8_t{128});
    }
    return true;
}

inline bool CopySurface(const Frame& frame,std::span<std::uint8_t> out) {
    using namespace ally::capture;
    return CopySurface(frame,out,out.size()>=GuestSurfaceBytes?CameraPitch:CameraWidth);
}

class Inbox {
public:
    bool Push(std::span<const std::uint8_t> packet,std::uint64_t now) {
        if (packet.size()<2 || !Payload(packet[0]) || packet.size()!=Payload(packet[0])+1) return false;
        const unsigned part=packet[0];
        std::lock_guard lock(mutex_);
        if (!part) { next_=0; started_=now; }
        if (part!=next_ || now-started_>=Expiry) { next_=0; return true; }
        std::copy(packet.begin()+1,packet.end(),pending_.begin()+part*Chunk);
        if (++next_==Chunks) { frame_.swap(pending_); latest_=now; next_=0; ++FramesReceived; }
        return true;
    }
    bool Read(std::span<std::uint8_t> guest,std::uint64_t now,std::size_t pitch=0) {
        std::lock_guard lock(mutex_);
        return latest_ && now-latest_<Expiry &&
            (pitch?CopySurface(frame_,guest,pitch):CopySurface(frame_,guest));
    }
#ifdef DOUBLE_SHOT_PRIVATE
    bool ReadFrame(Frame& out, std::uint64_t now) {
        std::lock_guard lock(mutex_);
        if (!latest_ || now-latest_>=Expiry) return false;
        out=frame_;
        return true;
    }
#endif
    void Clear() {
        std::lock_guard lock(mutex_); started_=latest_=0; next_=0;
    }
private:
    std::mutex mutex_;
    Frame frame_{},pending_{};
    std::uint64_t started_{},latest_{};
    unsigned next_{};
};
inline Inbox HostInbox;
}
