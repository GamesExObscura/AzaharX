// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "LinkCamera.h"
#include <mfreadwrite.h>
#include <wrl/implements.h>
#include <bit>
#include <memory>
#include <thread>

namespace gamepad::ally {
namespace cam=link_camera;
using Microsoft::WRL::ComPtr;

class CameraCallback final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,IMFSourceReaderCallback> {
public:
    HRESULT STDMETHODCALLTYPE OnReadSample(HRESULT hr,DWORD,DWORD flags,LONGLONG,IMFSample* sample) override {
        std::lock_guard lock(mutex_);
        status_=FAILED(hr)?hr:(flags&(MF_SOURCE_READERF_ERROR|MF_SOURCE_READERF_ENDOFSTREAM))?E_FAIL:S_OK;
        flags_=flags;sample_=sample; ready_=true; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnEvent(DWORD,IMFMediaEvent*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnFlush(DWORD) override { return S_OK; }
    bool Take(HRESULT& hr,DWORD& flags,ComPtr<IMFSample>& sample) {
        std::lock_guard lock(mutex_);
        if (!ready_) return false;
        sample=std::move(sample_);hr=status_;flags=flags_;ready_=false;return true;
    }
private:
    std::mutex mutex_;
    ComPtr<IMFSample> sample_;
    HRESULT status_{};
    DWORD flags_{};
    bool ready_{};
};

class CameraCapture {
public:
    CameraCapture():worker_([this](std::stop_token stop) {
        const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        if (FAILED(hr)) Fail("com",hr);
        else {
            try { Run(stop); } catch (...) { Fail("capture exception",E_FAIL); }
            CoUninitialize();
        }
        done_=true;
    }) {}
    const char* Error() const { return error_; }
    HRESULT ErrorCode() const { return error_code_; }
    bool Done() const { return done_; }
    void Stop() { worker_.request_stop(); }
    std::unique_ptr<cam::Frame> Take() {
        std::lock_guard lock(mutex_); return std::move(latest_);
    }
public:
    static bool ReadFrame(IMFSample* sample,UINT32 width,UINT32 height,LONG stride,cam::Frame& frame) {
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
        ComPtr<IMF2DBuffer2> surface;
        BYTE *first=nullptr,*base=nullptr;
        DWORD size=0;
        const auto check=[&](LONG pitch,std::size_t offset,std::size_t length) {
            const auto last=std::int64_t(offset)+std::int64_t(height-1)*pitch;
            return (pitch>=LONG(width*4) || pitch<=-LONG(width*4)) && last>=0 &&
                std::max(static_cast<std::size_t>(last),offset)+width*4<=length;
        };
        if (SUCCEEDED(buffer.As(&surface)) && SUCCEEDED(surface->Lock2DSize(MF2DBuffer_LockFlags_Read,&first,&stride,&base,&size))) {
            const auto offset=first-base;
            const bool ok=offset>=0 && check(stride,static_cast<std::size_t>(offset),size);
            if (ok) cam::PackRgb(frame,first,stride,width,height);
            surface->Unlock2D(); return ok;
        }
        if (FAILED(buffer->Lock(&base,nullptr,&size))) return false;
        const auto offset=stride<0?static_cast<std::size_t>(-std::int64_t(stride)*(height-1)):0;
        const bool ok=check(stride,offset,size);
        if (ok) cam::PackRgb(frame,base+offset,stride,width,height);
        buffer->Unlock(); return ok;
    }
private:
    void Fail(const char* stage,HRESULT hr) { error_code_=hr; error_=stage; }
    bool Ok(const char* stage,HRESULT hr) { if (SUCCEEDED(hr)) return true; Fail(stage,hr); return false; }
    bool ReadType(IMFSourceReader* reader,DWORD stream,UINT32& width,UINT32& height,LONG& stride) {
        ComPtr<IMFMediaType> output;
        if(!Ok("negotiated format",reader->GetCurrentMediaType(stream,&output))) return false;
        GUID subtype{};UINT32 strideAttr=0;
        if(FAILED(output->GetGUID(MF_MT_SUBTYPE,&subtype)) || subtype!=MFVideoFormat_RGB32 ||
           FAILED(MFGetAttributeSize(output.Get(),MF_MT_FRAME_SIZE,&width,&height)) ||
           !width || !height || width>4096 || height>2160) {
            Fail("capture dimensions/format",MF_E_INVALIDMEDIATYPE);return false;
        }
        if(SUCCEEDED(output->GetUINT32(MF_MT_DEFAULT_STRIDE,&strideAttr))) stride=std::bit_cast<LONG>(strideAttr);
        else if(!Ok("capture stride",MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1,width,&stride))) return false;
        return true;
    }
    void Run(std::stop_token stop) {
        ComPtr<IMFAttributes> attrs;
        if (!Ok("enumeration attributes",MFCreateAttributes(&attrs,1)) ||
            !Ok("enumeration source type",attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID))) return;
        struct Devices {
            IMFActivate** items{}; UINT32 count{};
            ~Devices(){for (UINT32 i=0;i<count;++i) items[i]->Release(); CoTaskMemFree(items);}
        } devices;
        if (!Ok("enumeration",MFEnumDeviceSources(attrs.Get(),&devices.items,&devices.count)) || stop.stop_requested()) return;
        if (!devices.count) { Fail("no camera found",MF_E_NOT_FOUND); return; }
        const auto callback=Microsoft::WRL::Make<CameraCallback>();
        if (!callback || FAILED(MFCreateAttributes(&attrs,3)) || FAILED(attrs->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK,callback.Get())) ||
            FAILED(attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING,TRUE))) { Fail("source reader attributes",E_FAIL); return; }
        auto* device=devices.items[0];
        struct CloseDevice { IMFActivate* device; ~CloseDevice(){device->ShutdownObject();} } close{device};
        ComPtr<IMFMediaSource> source;
        ComPtr<IMFSourceReader> reader;
        constexpr auto stream=static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        if (!Ok("camera activation",device->ActivateObject(IID_PPV_ARGS(&source))) ||
            !Ok("source reader",MFCreateSourceReaderFromMediaSource(source.Get(),attrs.Get(),&reader)) ||
            !Ok("disable other streams",reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE)) ||
            !Ok("video stream",reader->SetStreamSelection(stream,TRUE))) return;
        ComPtr<IMFMediaType> native;
        unsigned score=~0u;
        for (DWORD i=0;i<128 && !stop.stop_requested();++i) {
            ComPtr<IMFMediaType> type;
            UINT32 w=0,h=0;
            if (FAILED(reader->GetNativeMediaType(stream,i,&type))) break;
            if (FAILED(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&w,&h)) || w<160 || h<120 || w>1920 || h>1080) continue;
            const auto difference=static_cast<unsigned>(std::abs(int(w)-640)+std::abs(int(h)-480));
            if (difference<score) { native=std::move(type); score=difference; }
        }
        ComPtr<IMFMediaType> output;
        if (stop.stop_requested()) return;
        if (native) reader->SetCurrentMediaType(stream,nullptr,native.Get());
        if (FAILED(MFCreateMediaType(&output)) || FAILED(output->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)) ||
            FAILED(output->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_RGB32))) { Fail("RGB32 output attributes",E_FAIL); return; }
        if (!Ok("RGB32 format",reader->SetCurrentMediaType(stream,nullptr,output.Get()))) return;
        UINT32 width=0,height=0;
        LONG stride=0;
        if(!ReadType(reader.Get(),stream,width,height,stride)) return;
        auto due=Now(), deadline=due+5000000;
        bool pending=false;
        while (!stop.stop_requested()) {
            const auto now=Now();
            if (now>=deadline) { Fail("no usable samples",HRESULT_FROM_WIN32(ERROR_TIMEOUT)); break; }
            if (!pending && now>=due) {
                if (!Ok("request sample",reader->ReadSample(stream,0,nullptr,nullptr,nullptr,nullptr))) break;
                pending=true;
            }
            HRESULT hr=S_OK;
            DWORD flags=0;
            ComPtr<IMFSample> sample;
            if (pending && callback->Take(hr,flags,sample)) {
                if (!Ok("sample callback",hr)) break;
                if((flags&(MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED|MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED)) &&
                   !ReadType(reader.Get(),stream,width,height,stride)) break;
                pending=false; due=now+(sample?cam::Interval:20000);
                if (sample) {
                    auto frame=std::make_unique<cam::Frame>();
                    if (ReadFrame(sample.Get(),width,height,stride,*frame)) {
                        std::lock_guard lock(mutex_); latest_=std::move(frame); deadline=now+5000000;
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    std::mutex mutex_;
    std::unique_ptr<cam::Frame> latest_;
    std::atomic<const char*> error_{};
    std::atomic<HRESULT> error_code_{};
    std::atomic_bool done_{};
    std::jthread worker_;
};
}
