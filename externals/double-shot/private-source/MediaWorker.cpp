// SPDX-License-Identifier: MPL-2.0
#include "MediaWorker.h"
#include <algorithm>

namespace gamepad {
void MediaFeedbackPoller::Stop() noexcept { channel_.stopped_=true; }

bool MediaFeedbackPoller::Poll(std::uint64_t now) {
    if (channel_.stopped_) return false;
    if (control_.MediaSession()!=channel_.session_ || (step_ && now<*step_)) { Stop(); return false; }
    step_=now;
    if (!ping_ || now-*ping_>=HeartbeatIntervalUs) {
        ping_=now;
        if (!control_.Ping()) { Stop(); return false; }
    }
    if (channel_.stopped_) return false;
    if (!query_ || now-*query_>=(ready_?ActiveIntervalUs:WaitingIntervalUs)) {
        query_=now;
        gp_media_feedback feedback{};
        switch (control_.ReadMediaFeedback(feedback)) {
        case MediaFeedbackResult::Waiting:
            if (ready_) { Stop(); return false; }
            break;
        case MediaFeedbackResult::Snapshot:
            if (feedback.fault || (feedback.refresh_generation-generation_)>=0x80000000u) {
                Stop(); return false;
            }
            ready_=true; generation_=feedback.refresh_generation;
            break;
        default: Stop(); return false;
        }
        std::lock_guard lock(channel_.lock_);
        if (channel_.stopped_) return false;
        channel_.latest_=MediaFeedbackChannel::Update{now,generation_,ready_};
    }
    if (!channel_.stopped_ && ready_ && (!clock_query_ || now-*clock_query_>=ClockIntervalUs)) {
        clock_query_=now;
        MediaClockProbe probe{};
        switch (control_.ReadMediaClock(probe,time_)) {
        case MediaClockResult::Retry: break;
        case MediaClockResult::Sample: {
            std::lock_guard lock(channel_.lock_);
            if (channel_.stopped_) return false;
            channel_.clock_=probe;
            break;
        }
        default: Stop(); return false;
        }
    }
    return !channel_.stopped_;
}

void MediaWorker::Stop() noexcept {
    if (stopped_) return;
    channel_.stopped_=true; stopped_=true; encode_.reset(); clock_.Reset(); sender_.Stop(); usb_.Close();
}

std::optional<VideoEncodeTicket> MediaWorker::PlanVideo(std::uint64_t captured_us) {
    if (!Active() || direct_video_ || encode_ || sender_.HasPendingVideo() || last_picture_==UINT64_MAX) return {};
    native_video_=true;
    encode_=VideoEncodeTicket{channel_.session_,++last_picture_,sender_.VideoReference(),captured_us,generation_};
    return encode_;
}

bool MediaWorker::CompleteVideo(const VideoEncodeTicket& ticket,std::uint64_t reference,const DrhChunks& chunks) {
    if (encode_!=ticket) return false;
    encode_.reset();
    return Active() && ticket.refresh_generation==generation_ && (!reference || reference==ticket.reference) &&
        sender_.QueueVideo(ticket.picture,reference,ticket.captured_us,chunks);
}

void MediaWorker::CancelVideo(const VideoEncodeTicket& ticket) {
    if (encode_==ticket) encode_.reset();
}

std::optional<std::uint64_t> MediaWorker::Pump(std::uint64_t now) {
    if (now>UINT64_MAX-100000) Stop();
    if (channel_.stopped_) Stop();
    if (!stopped_) {
        std::optional<MediaClockProbe> probe;
        {
            std::unique_lock lock(channel_.lock_,std::try_to_lock);
            if (lock.owns_lock()) {
                if (channel_.latest_ && channel_.latest_->when<=now) latest_=channel_.latest_;
                if (channel_.clock_ && channel_.clock_->received_us<=now &&
                    (!last_clock_reply_ || channel_.clock_->received_us>*last_clock_reply_)) probe=channel_.clock_;
            }
        }
        if (probe) {
            last_clock_reply_=probe->received_us;
            if (probe->epoch!=channel_.session_.epoch ||
                !clock_.Observe(probe->sent_us,probe->received_us,probe->tsf_low,probe->epoch)) Stop();
        }
    }
    const bool fresh=latest_ && now>=latest_->when && now-latest_->when<FeedbackMaxAgeUs;
    if (started_ && !fresh) Stop();
    if (!stopped_ && !started_) {
        const auto stamp=clock_.At(now);
        if (fresh && latest_->ready && stamp && stamp->radio_epoch==channel_.session_.epoch &&
            stamp->uncertainty_us<=2000) started_=sender_.Start(channel_.session_.epoch,now);
        if (!started_) return now+UsbPollUs;
    }
    std::optional<std::uint64_t> wake;
    if (!stopped_ && generation_!=latest_->generation) {
        const gp_media_feedback feedback{channel_.session_.token,channel_.session_.epoch,latest_->generation,0};
        if (!recovery_.Apply(feedback,sender_)) Stop();
        else { generation_=latest_->generation; usb_.DiscardQueuedVideo(); }
    }
    if (channel_.stopped_) Stop();
    if (!stopped_) {
        wake=sender_.Pump(now,clock_,wire_);
        if (!wake || channel_.stopped_) Stop();
    }
    usb_.Pump(now);
    if (usb_.Failed()) Stop();
    if (stopped_) return usb_.Drained()?std::nullopt:std::optional{now+std::min(UsbPollUs,UINT64_MAX-now)};
    return std::min(*wake,now+UsbPollUs);
}
}
