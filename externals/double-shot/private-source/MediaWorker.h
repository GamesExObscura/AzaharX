// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "AsyncMediaUsb.h"
#include "HostProtocol.h"
#include "MediaRecovery.h"
#include <atomic>
#include <mutex>

namespace gamepad {
struct VideoEncodeTicket {
    MediaSessionId session;
    std::uint64_t picture,reference,captured_us;
    std::uint32_t refresh_generation;
    bool operator==(const VideoEncodeTicket&) const = default;
};

// One per pairing; immutable identity. No queue growth or CDC I/O on the media worker.
class MediaFeedbackChannel {
public:
    explicit MediaFeedbackChannel(MediaSessionId session):session_(session) {}
    void Stop() noexcept { stopped_=true; }
private:
    friend class MediaFeedbackPoller;
    friend class MediaWorker;
    struct Update { std::uint64_t when; std::uint32_t generation; bool ready; };
    const MediaSessionId session_;
    std::mutex lock_;
    std::optional<Update> latest_;
    std::optional<MediaClockProbe> clock_;
    std::atomic_bool stopped_{};
};

// Call on the CDC owner, not on the media or encoder thread. A successful
// pairing request is necessary but does not permit streaming on its own.
// Both workers use the same monotonic microsecond clock.
class MediaFeedbackPoller {
public:
    static constexpr std::uint64_t ActiveIntervalUs=25000, WaitingIntervalUs=100000,
        HeartbeatIntervalUs=250000,ClockIntervalUs=25000;
    MediaFeedbackPoller(HostProtocol& control,MediaFeedbackChannel& channel,HostTimeSource time={})
        :control_(control),channel_(channel),time_(time) {}
    MediaFeedbackPoller(const MediaFeedbackPoller&)=delete;
    MediaFeedbackPoller& operator=(const MediaFeedbackPoller&)=delete;
    bool Poll(std::uint64_t now_us);
    void Stop() noexcept; // Call before release or closing the transport.
private:
    HostProtocol& control_;
    MediaFeedbackChannel& channel_;
    HostTimeSource time_;
    std::optional<std::uint64_t> step_,query_,ping_,clock_query_;
    std::uint32_t generation_{};
    bool ready_{};
};

// One owner for media and its calibrated TSF clock. No endpoint discovery or
// physical activation. Pump until drained after Stop, before destroying the transfer.
class MediaWorker {
public:
    static constexpr std::uint64_t FeedbackMaxAgeUs=250000, UsbPollUs=250;
    MediaWorker(MediaFeedbackChannel& channel,MediaTransfer& transfer)
        :channel_(channel),usb_(transfer),
         wire_(clock_,usb_,channel.session_.token,channel.session_.epoch),
         recovery_(channel.session_.token,channel.session_.epoch) {}
    std::optional<std::uint64_t> Pump(std::uint64_t now_us);
    // Media-owner methods. The caller transports the ticket and owned frame
    // buffers to/from the encoder. At most one native encode may be outstanding.
    std::optional<VideoEncodeTicket> PlanVideo(std::uint64_t captured_us);
    bool CompleteVideo(const VideoEncodeTicket&,std::uint64_t encoded_reference,const DrhChunks&);
    void CancelVideo(const VideoEncodeTicket&);
    // Direct entry for fixtures and pre-encoded sources, not the native producer.
    bool QueueVideo(std::uint64_t picture,std::uint64_t reference,std::uint64_t captured_us,const DrhChunks& chunks) {
        if (!Active() || native_video_ || !sender_.QueueVideo(picture,reference,captured_us,chunks)) return false;
        direct_video_=true; return true;
    }
    bool QueueAudio(std::span<const std::int16_t> pcm) { return Active() && sender_.QueueAudio(pcm); }
    bool WantsLiveAudio() const { return Active() && sender_.AudioSlotEmpty(); }
    bool SetRumble(bool on,std::uint64_t now,std::uint32_t duration) {
        return Active() && sender_.SetRumble(on,now,duration);
    }
    bool Active() const { return started_ && !stopped_ && !channel_.stopped_; }
    bool NeedsIdr() const { return sender_.NeedsIdr(); }
    bool Drained() const { return usb_.Drained(); }
    void Stop() noexcept;
private:
    MediaFeedbackChannel& channel_;
    RadioClock clock_;
    AsyncMediaUsb usb_;
    MediaWireSink wire_;
    MediaRecovery recovery_;
    MediaSender sender_;
    std::optional<MediaFeedbackChannel::Update> latest_;
    std::optional<std::uint64_t> last_clock_reply_;
    std::optional<VideoEncodeTicket> encode_;
    std::uint64_t last_picture_{};
    std::uint32_t generation_{};
    bool started_{},stopped_{},native_video_{},direct_video_{};
};
}
