#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include "AllyLan.h"
#include "AllyCameraCapture.h"
#include <iostream>

using namespace gamepad::ally;
static void Check(HRESULT hr){if(FAILED(hr)) throw std::runtime_error("Media Foundation fixture failed");}
static void Paint(BYTE* first,LONG pitch){
    for(unsigned y=0;y<2;y++) for(unsigned x=0;x<2;x++) {
        BYTE* p=first+static_cast<std::ptrdiff_t>(y)*pitch+4*x;
        p[0]=y?255:0;p[1]=0;p[2]=y?0:255;p[3]=0;
    }
}
static void Verify(IMFMediaBuffer* buffer,LONG pitch){
    ComPtr<IMFSample> sample;Check(MFCreateSample(&sample));Check(sample->AddBuffer(buffer));
    gamepad::link_camera::Frame frame{};
    if(!CameraCapture::ReadFrame(sample.Get(),2,2,pitch,frame) || frame[0]!=82 ||
       frame[239*320]!=41) throw std::runtime_error("Camera row/pitch/color conversion failed");
    if(CameraCapture::ReadFrame(sample.Get(),2,2,4,frame))
        throw std::runtime_error("Short camera pitch accepted");
}
static void VerifyWiiUSurface(){
    namespace camera=gamepad::link_camera;
    namespace capture=gamepad::ally::capture;
    static_assert(camera::NativeSurfaceBytes(640,480)==552960);
    static_assert(camera::NativeSurfaceBytes(480,640)==0);
    camera::Frame frame{};
    for(unsigned y=0;y<camera::Height;y++) for(unsigned x=0;x<camera::Width;x++)
        frame[y*camera::Width+x]=static_cast<BYTE>(16+(x+y)%220);
    for(unsigned y=0;y<camera::Height/2;y++) for(unsigned x=0;x<camera::Width;x+=2){
        frame[camera::Width*camera::Height+y*camera::Width+x]=static_cast<BYTE>(32+x/2);
        frame[camera::Width*camera::Height+y*camera::Width+x+1]=static_cast<BYTE>(48+y);
    }
    camera::Inbox inbox;
    const auto push=[&](std::uint64_t now){
        for(unsigned part=0;part<camera::Chunks;part++){
            Bytes packet{static_cast<BYTE>(part)};
            const auto first=frame.begin()+part*camera::Chunk;
            packet.insert(packet.end(),first,first+camera::Payload(part));
            if(!inbox.Push(packet,now)) throw std::runtime_error("Camera packet rejected");
        }
    };
    push(100);
    // Reproduce TANK's valid allocation independently of its unset render hints.
    std::vector<BYTE> native(camera::NativeSurfaceBytes(640,480)+32,0xcd);
    const auto nativeSize=native.size()-32;
    if(!inbox.Read({native.data(),nativeSize},101,capture::CameraPitch) ||
       !std::all_of(native.begin()+nativeSize,native.end(),[](auto value){return value==0xcd;}))
        throw std::runtime_error("TANK-sized target prefix copy failed");
    if(inbox.Read({native.data(),nativeSize-1},101,capture::CameraPitch))
        throw std::runtime_error("Undersized native target allocation accepted");
    for(const auto pitch:{capture::CameraWidth,capture::CameraPitch,std::size_t{1024}}){
        const auto size=pitch*capture::CameraHeight*3/2;
        std::vector<BYTE> surface(size+32,0xcd);
        if(!inbox.Read({surface.data(),size},101,pitch==1024?pitch:0)) throw std::runtime_error("Wii U camera surface read failed");
        for(unsigned y=0;y<capture::CameraHeight;y++) for(unsigned x=0;x<pitch;x++){
            const auto expected=x<capture::CameraWidth?frame[(y/2)*camera::Width+x/2]:16;
            if(surface[y*pitch+x]!=expected) throw std::runtime_error("Wii U luma/padding mismatch");
        }
        for(unsigned y=0;y<capture::CameraHeight/2;y++) for(unsigned x=0;x<pitch;x++){
            const auto expected=x<capture::CameraWidth?
                frame[camera::Width*camera::Height+(y/2)*camera::Width+((x/2)&~1u)+(x&1u)]:128;
            if(surface[(capture::CameraHeight+y)*pitch+x]!=expected) throw std::runtime_error("Wii U chroma/padding mismatch");
        }
        if(!std::all_of(surface.begin()+size,surface.end(),[](auto value){return value==0xcd;}))
            throw std::runtime_error("Camera surface overflow");
        if(inbox.Read({surface.data(),size},100+camera::Expiry)) throw std::runtime_error("Stale camera accepted");
    }
    std::array<BYTE,16> short_buffer{};
    if(inbox.Read(short_buffer,101)) throw std::runtime_error("Short camera surface accepted");
    if(inbox.Read(short_buffer,101,1024)) throw std::runtime_error("Short pitched camera surface accepted");
    std::vector<BYTE> invalid(capture::GuestSurfaceBytes,0xcd);
    if(inbox.Read(invalid,101,639) || inbox.Read(invalid,101,769) ||
       !std::all_of(invalid.begin(),invalid.end(),[](auto value){return value==0xcd;}))
        throw std::runtime_error("Invalid camera pitch wrote outside its contract");
    inbox.Clear();
    if(inbox.Read(short_buffer,102)) throw std::runtime_error("Camera survived disconnect clear");
    push(200);
    std::vector<BYTE> recovered(capture::GuestSurfaceBytes);
    if(!inbox.Read(recovered,201)) throw std::runtime_error("Camera did not recover after reconnect");
}
int main(){
    try{
        Check(CoInitializeEx(nullptr,COINIT_MULTITHREADED));Check(MFStartup(MF_VERSION));
        for(LONG pitch:{12L,-12L}) {
            ComPtr<IMFMediaBuffer> buffer;Check(MFCreateMemoryBuffer(24,&buffer));
            BYTE* data=nullptr;Check(buffer->Lock(&data,nullptr,nullptr));
            Paint(data+(pitch<0?12:0),pitch);Check(buffer->Unlock());Check(buffer->SetCurrentLength(24));
            Verify(buffer.Get(),pitch);
        }
        auto callback=Microsoft::WRL::Make<CameraCallback>();
        Check(callback->OnReadSample(S_OK,0,MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED,0,nullptr));
        HRESULT hr{};DWORD flags{};ComPtr<IMFSample> sample;
        if(!callback->Take(hr,flags,sample) || FAILED(hr) || flags!=MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
            throw std::runtime_error("Normal camera format change rejected");
        Check(callback->OnReadSample(MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED,0,0,0,nullptr));
        if(!callback->Take(hr,flags,sample) || SUCCEEDED(hr)) throw std::runtime_error("Device loss not reported");
        VerifyWiiUSurface();
        Check(MFShutdown());CoUninitialize();
        std::cout<<"PASS: real MF memory samples, RGB32 stride/color/device notifications; native stream dimensions and TANK 552960-byte target prefix, exact/short allocations and canaries; complete 640/768/1024-pitch planes, stale/clear/reconnect paths; no camera activated\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
