// SPDX-License-Identifier: GPL-3.0-only
// Physical GamePad USB transport. Each call retains a complete protocol record.
// Microsoft: devio/overlapped-operations and ioapiset/nf-ioapiset-cancelioex.
// PacketBytes=60, Depth=8 are candidates from the local Toffee transport;
// their effect on the actual C5 USB driver must be measured, not assumed.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <atomic>
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace doubleshot::device {
class BoundedWriter {
    struct Slot {OVERLAPPED operation{};DWORD requested{};bool pending{};};
    std::array<Slot,8> slots_{};
public:
    unsigned peak_pending{},write_calls{},cancelled{};
    BoundedWriter(){
        for(auto& s:slots_){s.operation.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            if(!s.operation.hEvent){for(auto& old:slots_)if(old.operation.hEvent)CloseHandle(old.operation.hEvent);throw std::runtime_error("completion event");}}
    }
    BoundedWriter(const BoundedWriter&)=delete;
    ~BoundedWriter(){for(auto& s:slots_)CloseHandle(s.operation.hEvent);}
    DWORD Write(HANDLE handle,std::span<const std::uint8_t> bytes,unsigned packet=60,unsigned depth=8,
                const std::atomic_bool* stop=nullptr,unsigned timeout_ms=1000){
        if(!packet||packet>8192||!depth||depth>slots_.size())return ERROR_INVALID_PARAMETER;
        DWORD error=0;std::size_t offset=0;unsigned pending=0;
        auto deadline=GetTickCount64()+timeout_ms;
        while(!error&&(offset<bytes.size()||pending)){
            if(stop&&stop->load()){error=ERROR_OPERATION_ABORTED;break;}
            for(unsigned i=0;i<depth&&offset<bytes.size();++i){auto& s=slots_[i];if(s.pending)continue;
                const auto event=s.operation.hEvent;s.operation={};s.operation.hEvent=event;ResetEvent(event);
                s.requested=DWORD(std::min<std::size_t>(packet,bytes.size()-offset));
                const bool accepted=WriteFile(handle,bytes.data()+offset,s.requested,nullptr,&s.operation)!=FALSE;
                if(!accepted&&GetLastError()!=ERROR_IO_PENDING){error=GetLastError();break;}
                s.pending=true;++pending;++write_calls;peak_pending=std::max(peak_pending,pending);offset+=s.requested;
            }
            if(error||!pending)break;
            // Idle manual-reset events are deliberately excluded from this wait.
            std::array<HANDLE,8> events{};unsigned count=0;
            for(auto& s:slots_)if(s.pending)events[count++]=s.operation.hEvent;
            const auto wait=WaitForMultipleObjects(count,events.data(),FALSE,5);
            if(wait==WAIT_FAILED){error=GetLastError();break;}
            bool progressed=false;
            for(auto& s:slots_)if(s.pending&&HasOverlappedIoCompleted(&s.operation)){
                DWORD written{};const bool ok=GetOverlappedResult(handle,&s.operation,&written,FALSE)!=FALSE;
                s.pending=false;--pending;progressed=true;
                if(!ok){error=GetLastError();break;}
                if(written!=s.requested){error=ERROR_WRITE_FAULT;break;}
            }
            if(progressed)deadline=GetTickCount64()+timeout_ms;
            else if(GetTickCount64()>=deadline)error=ERROR_TIMEOUT;
        }
        // Cancellation is a request: retain both data and OVERLAPPED storage
        // until each issued operation has completed, as required by Win32.
        if(error){
            for(auto& s:slots_)if(s.pending){CancelIoEx(handle,&s.operation);++cancelled;}
            for(auto& s:slots_)if(s.pending){DWORD ignored{};GetOverlappedResult(handle,&s.operation,&ignored,TRUE);s.pending=false;}
        }
        return error;
    }
};
class AsyncReader {
    OVERLAPPED operation_{};
public:
    AsyncReader(){operation_.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);if(!operation_.hEvent)throw std::runtime_error("USB read event");}
    ~AsyncReader(){CloseHandle(operation_.hEvent);}
    DWORD Read(HANDLE handle,std::span<std::uint8_t> bytes,DWORD& count,const std::atomic_bool& stop){
        const auto event=operation_.hEvent;operation_={};operation_.hEvent=event;ResetEvent(event);count=0;
        if(ReadFile(handle,bytes.data(),DWORD(bytes.size()),&count,&operation_))return 0;
        auto error=GetLastError();if(error!=ERROR_IO_PENDING)return error;
        for(;;){
            const auto wait=WaitForSingleObject(event,5);
            if(wait==WAIT_OBJECT_0){if(GetOverlappedResult(handle,&operation_,&count,FALSE))return 0;return GetLastError();}
            if(wait==WAIT_FAILED||stop){
                error=stop?ERROR_OPERATION_ABORTED:GetLastError();CancelIoEx(handle,&operation_);
                DWORD ignored{};GetOverlappedResult(handle,&operation_,&ignored,TRUE);return error;
            }
        }
    }
};
}
