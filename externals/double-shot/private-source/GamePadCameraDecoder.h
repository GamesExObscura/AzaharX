// SPDX-License-Identifier: MIT
#pragma once
#include "CameraAnnexB.h"
#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>
#include <array>
#include <memory>
#include <stdexcept>
namespace doubleshot::camera {
using Frame=std::array<std::uint8_t,FrameBytes>;
class Decoder {
public:
    enum class Status {NeedsProfile,Rejected,Decoding,Ready};
    Status State()const{return state_;}
    bool Ready(std::uint64_t now)const{return latest_&&now>=latest_&&now-latest_<750000;}
    void Reset(){codec_.Reset();latest_=last_=0;state_=Status::NeedsProfile;}
    std::unique_ptr<Frame> Feed(std::span<const std::uint8_t> bytes,std::uint64_t now){
        const auto desc=Inspect(bytes);if(!desc.valid){Reset();state_=Status::Rejected;return {};}
        if(last_&&(now<last_||now-last_>750000))Reset();last_=now;
        if(!codec_&&!(desc.sps&&desc.pps&&desc.idr)){state_=Status::NeedsProfile;return {};}
        if(codec_&&desc.sps&&(desc.width!=width_||desc.height!=height_)){Reset();last_=now;}
        if(!codec_&&!(desc.sps&&desc.pps&&desc.idr)){state_=Status::NeedsProfile;return {};}
        try{
            if(!codec_)Start(desc.width,desc.height);
            Microsoft::WRL::ComPtr<IMFSample> sample;Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
            Check(MFCreateSample(&sample));Check(MFCreateMemoryBuffer(DWORD(bytes.size()),&buffer));
            BYTE* target{};Check(buffer->Lock(&target,nullptr,nullptr));std::copy(bytes.begin(),bytes.end(),target);Check(buffer->Unlock());
            Check(buffer->SetCurrentLength(DWORD(bytes.size())));Check(sample->AddBuffer(buffer.Get()));
            Check(sample->SetSampleTime(LONGLONG(number_++)*1250000));Check(sample->SetSampleDuration(1250000));
            if(desc.idr)sample->SetUINT32(MFSampleExtension_CleanPoint,TRUE);
            std::unique_ptr<Frame> frame;
            auto hr=codec_->ProcessInput(0,sample.Get(),0);
            if(hr==MF_E_NOTACCEPTING){Drain(frame);hr=codec_->ProcessInput(0,sample.Get(),0);}Check(hr);Drain(frame);
            if(frame){latest_=now;state_=Status::Ready;}else state_=Status::Decoding;
            return frame;
        }catch(...){Reset();state_=Status::Rejected;return {};}
    }
private:
    static void Check(HRESULT hr){if(FAILED(hr))throw std::runtime_error("Bounded camera decode failed");}
    void Start(unsigned width,unsigned height){
        width_=width;height_=height;number_=0;
        Check(CoCreateInstance(CLSID_CMSH264DecoderMFT,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&codec_)));
        Microsoft::WRL::ComPtr<IMFAttributes> attributes;if(SUCCEEDED(codec_->GetAttributes(&attributes)))attributes->SetUINT32(MF_LOW_LATENCY,TRUE);
        Microsoft::WRL::ComPtr<IMFMediaType> type;Check(MFCreateMediaType(&type));
        Check(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));Check(type->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_H264));
        Check(MFSetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,width,height));Check(type->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
        Check(codec_->SetInputType(0,type.Get(),0));Select();
        Check(codec_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0));Check(codec_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0));
    }
    void Select(){
        for(unsigned i=0;i<20;++i){
            Microsoft::WRL::ComPtr<IMFMediaType> type;Check(codec_->GetOutputAvailableType(0,i,&type));GUID subtype{};
            if(FAILED(type->GetGUID(MF_MT_SUBTYPE,&subtype))||subtype!=MFVideoFormat_NV12)continue;
            UINT32 w{},h{},pitch{};Check(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&w,&h));
            if(w!=width_||h!=height_||w>640||h>480)throw std::runtime_error("Camera dimensions changed outside the checked profile");
            type->GetUINT32(MF_MT_DEFAULT_STRIDE,&pitch);pitch_=pitch?pitch:w;
            if(pitch_<w||pitch_>4096)throw std::runtime_error("Camera pitch out of bounds");
            Check(codec_->SetOutputType(0,type.Get(),0));Check(codec_->GetOutputStreamInfo(0,&info_));
            if(info_.cbSize>4*1024*1024)throw std::runtime_error("Camera output allocation out of bounds");return;
        }throw std::runtime_error("Camera NV12 output unavailable");
    }
    void Copy(IMFSample* sample,Frame& frame){
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;Check(sample->ConvertToContiguousBuffer(&buffer));
        BYTE* data{};DWORD length{};Check(buffer->Lock(&data,nullptr,&length));
        if(length<std::size_t(pitch_)*height_*3/2){buffer->Unlock();throw std::runtime_error("Truncated camera NV12 surface");}
        for(unsigned y=0;y<Height;++y)for(unsigned x=0;x<Width;++x)frame[y*Width+x]=data[(y*height_/Height)*pitch_+x*width_/Width];
        for(unsigned y=0;y<Height/2;++y)for(unsigned x=0;x<Width;x+=2){
            const auto source=pitch_*height_+(y*(height_/2)/(Height/2))*pitch_+((x*width_/Width)&~1u);
            const auto target=Width*Height+y*Width+x;frame[target]=data[source];frame[target+1]=data[source+1];
        }Check(buffer->Unlock());
    }
    void Drain(std::unique_ptr<Frame>& frame){
        for(unsigned i=0;i<8;++i){
            Microsoft::WRL::ComPtr<IMFSample> sample;
            if(!(info_.dwFlags&MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)){
                Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;Check(MFCreateSample(&sample));
                Check(MFCreateAlignedMemoryBuffer(info_.cbSize,info_.cbAlignment?info_.cbAlignment-1:0,&buffer));Check(sample->AddBuffer(buffer.Get()));
            }
            MFT_OUTPUT_DATA_BUFFER out{};out.pSample=sample.Get();DWORD flags{};const auto hr=codec_->ProcessOutput(0,1,&out,&flags);
            if(out.pEvents)out.pEvents->Release();if(out.pSample!=sample.Get())sample.Attach(out.pSample);
            if(hr==MF_E_TRANSFORM_NEED_MORE_INPUT)return;if(hr==MF_E_TRANSFORM_STREAM_CHANGE){Select();continue;}Check(hr);
            if(sample&&!(out.dwStatus&MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE)){auto latest=std::make_unique<Frame>();Copy(sample.Get(),*latest);frame=std::move(latest);}
        }throw std::runtime_error("Camera decoder output did not drain");
    }
    Microsoft::WRL::ComPtr<IMFTransform> codec_;MFT_OUTPUT_STREAM_INFO info_{};
    unsigned width_{},height_{},pitch_{},number_{};std::uint64_t latest_{},last_{};Status state_{Status::NeedsProfile};
};
}
