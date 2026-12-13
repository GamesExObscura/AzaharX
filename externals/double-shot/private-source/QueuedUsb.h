// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AsyncUsb.h"
#include <deque>
#include <future>
#include <thread>
#include <condition_variable>
#include <memory>
#include <vector>
namespace doubleshot::device {
// Own complete records until all their I/O completes. Keep the serial write
// queue populated across record boundaries. Urgent audio/control can take the
// next record position; an already partially submitted record remains atomic.
class QueuedUsb {
    struct Job {
        std::vector<std::uint8_t> bytes;std::promise<DWORD> promise;
        std::size_t submitted{},completed{};bool urgent{},settled{};
    };
    struct Slot {OVERLAPPED op{};std::shared_ptr<Job> job;DWORD requested{};bool pending{};};
public:
    using Ticket=std::shared_future<DWORD>;
    std::atomic_uint write_calls{},video_write_calls{},peak_pending{};
    QueuedUsb(HANDLE handle,unsigned packet=60,unsigned depth=32,unsigned timeoutMs=1000,std::size_t limit=131072):handle_(handle),packet_(packet),depth_(depth),timeout_(timeoutMs),limit_(limit){
        if(!packet||packet>8192||!depth||depth>64||packet*depth>4096)throw std::runtime_error("USB pipeline bounds");
        for(auto& slot:slots_){slot.op.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);if(!slot.op.hEvent){for(auto& s:slots_)if(s.op.hEvent)CloseHandle(s.op.hEvent);throw std::runtime_error("USB pipeline event");}}
        try{thread_=std::jthread([this]{Run();});}
        catch(...){for(auto& slot:slots_)CloseHandle(slot.op.hEvent);throw;}
    }
    ~QueuedUsb(){Abort();if(thread_.joinable())thread_.join();for(auto& slot:slots_)CloseHandle(slot.op.hEvent);}
    Ticket Submit(std::vector<std::uint8_t> bytes,bool urgent){
        auto job=std::make_shared<Job>();job->bytes=std::move(bytes);job->urgent=urgent;auto ticket=job->promise.get_future().share();
        {std::lock_guard guard(lock_);DWORD error=0;
            if(stopping_)error=error_?error_.load():ERROR_OPERATION_ABORTED;
            else if(job->bytes.empty())error=ERROR_INVALID_PARAMETER;
            else if(held_.load()+job->bytes.size()>limit_)error=ERROR_NOT_ENOUGH_QUOTA;
            if(error){job->settled=true;job->promise.set_value(error);return ticket;}
            held_+=job->bytes.size();(urgent?urgent_:normal_).push_back(job);
        }wake_.notify_one();return ticket;
    }
    void Abort(){stopping_=true;wake_.notify_all();}
    DWORD Wait(const Ticket& ticket,const std::atomic_bool* stop=nullptr){
        while(ticket.wait_for(std::chrono::milliseconds(2))!=std::future_status::ready)if(stop&&stop->load())Abort();
        return ticket.get();
    }
private:
    void Settle(const std::shared_ptr<Job>& job,DWORD error){if(!job||job->settled)return;job->settled=true;held_-=job->bytes.size();job->promise.set_value(error);}
    std::shared_ptr<Job> Next(){std::lock_guard guard(lock_);auto& queue=urgent_.empty()?normal_:urgent_;if(queue.empty())return {};auto job=queue.front();queue.pop_front();return job;}
    void Run()noexcept{
        DWORD error=0;unsigned pending=0;std::shared_ptr<Job> current;auto progressed=GetTickCount64();
        try{
            while(!stopping_){
                for(auto& slot:slots_)if(slot.pending&&HasOverlappedIoCompleted(&slot.op)){
                    DWORD written{};if(!GetOverlappedResult(handle_,&slot.op,&written,FALSE)){error=GetLastError();break;}
                    if(written!=slot.requested){error=ERROR_WRITE_FAULT;break;}
                    slot.pending=false;--pending;slot.job->completed+=written;
                    if(slot.job->completed==slot.job->bytes.size())Settle(slot.job,0);
                    slot.job.reset();progressed=GetTickCount64();
                }
                if(error)break;
                for(unsigned i=0;i<depth_;++i){auto& slot=slots_[i];if(slot.pending)continue;
                    if(!current)current=Next();if(!current)break;
                    const auto event=slot.op.hEvent;slot.op={};slot.op.hEvent=event;ResetEvent(event);
                    slot.requested=DWORD(std::min<std::size_t>(packet_,current->bytes.size()-current->submitted));slot.job=current;
                    if(!WriteFile(handle_,current->bytes.data()+current->submitted,slot.requested,nullptr,&slot.op)&&GetLastError()!=ERROR_IO_PENDING){error=GetLastError();break;}
                    current->submitted+=slot.requested;slot.pending=true;++pending;++write_calls;if(!current->urgent)++video_write_calls;
                    auto peak=peak_pending.load();while(peak<pending&&!peak_pending.compare_exchange_weak(peak,pending)){}
                    if(current->submitted==current->bytes.size())current.reset();
                }
                if(error)break;
                if(pending){
                    std::array<HANDLE,64> events{};unsigned count=0;for(auto& slot:slots_)if(slot.pending)events[count++]=slot.op.hEvent;
                    if(WaitForMultipleObjects(count,events.data(),FALSE,2)==WAIT_FAILED){error=GetLastError();break;}
                    if(GetTickCount64()-progressed>timeout_&&!std::any_of(slots_.begin(),slots_.end(),[](const Slot& s){return s.pending&&HasOverlappedIoCompleted(&s.op);})){error=ERROR_TIMEOUT;break;}
                }else{
                    progressed=GetTickCount64();std::unique_lock guard(lock_);wake_.wait_for(guard,std::chrono::milliseconds(2),[&]{return stopping_||!urgent_.empty()||!normal_.empty();});
                }
            }
        }catch(...){error=ERROR_NOT_ENOUGH_MEMORY;}
        if(!error)error=ERROR_OPERATION_ABORTED;error_=error;stopping_=true;
        // Cancel first, then drain before releasing any bytes/OVERLAPPED storage.
        for(auto& slot:slots_)if(slot.pending)CancelIoEx(handle_,&slot.op);
        for(auto& slot:slots_){if(slot.pending){DWORD ignored{};GetOverlappedResult(handle_,&slot.op,&ignored,TRUE);slot.pending=false;}Settle(slot.job,error);slot.job.reset();}
        Settle(current,error);
        std::lock_guard guard(lock_);for(auto& job:urgent_)Settle(job,error);for(auto& job:normal_)Settle(job,error);urgent_.clear();normal_.clear();
    }
    HANDLE handle_;unsigned packet_,depth_,timeout_;std::size_t limit_;std::array<Slot,64> slots_{};
    std::jthread thread_;std::mutex lock_;std::condition_variable wake_;std::deque<std::shared_ptr<Job>> normal_,urgent_;
    std::atomic_bool stopping_{};std::atomic<DWORD> error_{};std::atomic_size_t held_{};
};
}
