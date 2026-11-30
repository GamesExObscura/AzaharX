// SPDX-License-Identifier: MPL-2.0
#include "MediaSender.h"
#include <algorithm>
#include <utility>

namespace gamepad {
namespace {
constexpr std::uint64_t VideoSlack = 500, AudioSlack = 1000;
constexpr std::uint64_t MaxPictureAge = 50000;
constexpr std::uint32_t MaxClockUncertainty = 2000;
constexpr std::array<std::int16_t, MediaSender::AudioSamples> Silence{};

void AdvanceThirds(std::uint64_t& next, unsigned& fraction, unsigned thirds) {
    fraction += thirds;
    next += fraction/3;
    fraction %= 3;
}
void AdvanceSequence(std::uint16_t& seq) {
    seq = static_cast<std::uint16_t>((seq+1)&1023);
}
}

bool MediaSender::Start(std::uint32_t epoch, std::uint64_t now) {
    if (epoch_ || !epoch || now > UINT64_MAX-100000) return false;
    epoch_ = epoch;
    last_now_ = audio_at_ = format_at_ = now;
    return true;
}

void MediaSender::Stop() { *this = {}; }

bool MediaSender::QueueVideo(std::uint64_t id, std::uint64_t reference,
                             std::uint64_t captured, const DrhChunks& chunks) {
    if (!epoch_ || id <= newest_picture_ || reference >= id ||
        (captured <= last_now_ && last_now_-captured > MaxPictureAge) ||
        (reference && reference != VideoReference()))
        return false;
    std::uint16_t ignored_seq = 0;
    auto packets = PacketizeVideo(chunks, RadioTime{0,0,epoch_}, !reference, false, ignored_seq);
    if (!packets) return false;
    // Keep half a millisecond of dispatch headroom before each chunk deadline.
    auto first = packets->begin();
    while (first != packets->end()) {
        auto end = std::find_if(first, packets->end(), [first](const MediaDatagram& p) {
            return p.chunk != first->chunk;
        });
        const auto count = static_cast<std::uint32_t>(end-first);
        const auto window = first->deadline_offset_us-first->not_before_offset_us-
            static_cast<std::uint32_t>(VideoSlack);
        for (std::uint32_t i = 1; i < count; ++i)
            first[i].not_before_offset_us += window*i/(count-1);
        first = end;
    }
    pending_ = Picture{id,reference,captured,std::move(*packets)};
    newest_picture_ = id;
    return true;
}

bool MediaSender::QueueAudio(std::span<const std::int16_t> pcm) {
    if (!epoch_ || pcm.size() != AudioSamples) return false;
    if (audio_count_ == AudioCapacity) {
        audio_head_ = (audio_head_+1)%AudioCapacity;
        --audio_count_;
    }
    auto& entry = audio_[(audio_head_+audio_count_)%AudioCapacity];
    std::copy(pcm.begin(), pcm.end(), entry.begin());
    ++audio_count_;
    return true;
}

bool MediaSender::SetRumble(bool on, std::uint64_t now, std::uint32_t duration) {
    return epoch_ && now >= last_now_ && rumble_.Set(epoch_,on,now,duration);
}

void MediaSender::DropVideo() {
    active_.reset();
    last_picture_ = 0;
    if (pending_ && pending_->reference) pending_.reset();
}

void MediaSender::RequestIdr() {
    DropVideo();
    slot_.reset();
}

void MediaSender::PumpAudio(std::uint64_t now, const RadioTime& clock, MediaSink& sink) {
    if (now < audio_at_) return;
    if (now-audio_at_ > AudioSlack) {
        // Old PCM no longer belongs to the playhead. Recover with silence
        // rather than draining stale audio in a burst.
        audio_at_ = now;
        audio_fraction_ = 0;
        audio_count_ = 0;
    }
    const auto pcm = std::span(audio_count_ ? audio_[audio_head_] : Silence);
    const auto stamp = clock.low_microseconds-static_cast<std::uint32_t>(now-audio_at_);
    auto candidate = audio_seq_;
    auto packet = PacketizePadAudio(pcm, RadioTime{stamp,clock.uncertainty_us,epoch_},
        candidate, rumble_.Active(epoch_,now));
    if (sink.TrySend(MediaPlane::Audio,epoch_,packet->bytes,audio_at_+AudioSlack))
        audio_seq_ = candidate;
    if (audio_count_) {
        audio_head_ = (audio_head_+1)%AudioCapacity;
        --audio_count_;
    }
    AdvanceThirds(audio_at_,audio_fraction_,26000);
}

void MediaSender::PumpFormat(std::uint64_t now, const RadioTime& clock, MediaSink& sink) {
    if (now < format_at_) return;
    // Capture-derived format profile. Unknown outer bytes are retained as
    // observed values, not interpreted as lengths or sequence numbers.
    std::array<std::uint8_t,32> bytes{4,0,0,0,0x10,0x10,0x81,8,0,0,0,0,
        0x80,0x3e,0,0,0x80,0x3e,0,0,8,0x52,0,0,8,0x52,0,0,0,0,0,0};
    if (now-format_at_ > VideoSlack) {
        format_at_ = now;
        format_fraction_ = 0;
    }
    const auto stamp = clock.low_microseconds-1250u;
    for (unsigned i = 0; i < 4; ++i)
        bytes[8+i] = static_cast<std::uint8_t>(stamp>>(i*8));
    slot_.reset();
    if (sink.TrySend(MediaPlane::Format,epoch_,bytes,format_at_+VideoSlack)) {
        if (post_idr_) post_idr_ = false;
        else slot_ = Slot{now+VideoLeadUs,stamp};
    }
    AdvanceThirds(format_at_,format_fraction_,50050);
}

void MediaSender::PumpVideo(std::uint64_t now, MediaSink& sink) {
    if (active_) {
        const auto& next = active_->packets[active_->next];
        const auto target = active_at_+next.not_before_offset_us;
        if (now > std::min(target+VideoSlack,active_at_+next.deadline_offset_us))
            DropVideo();
    }
    if (slot_ && now >= slot_->start) {
        const auto slot = *slot_;
        slot_.reset();
        if (pending_ && now >= pending_->captured && now-pending_->captured > MaxPictureAge)
            pending_.reset();
        if (!active_ && now-slot.start <= VideoSlack && pending_ &&
            now >= pending_->captured &&
            (!pending_->reference || pending_->reference == last_picture_)) {
            active_.swap(pending_);
            active_at_ = slot.start;
            active_stamp_ = slot.stamp;
            // The next format can be due before this frame's final chunk.
            post_idr_ = !active_->reference;
        }
    }
    if (!active_) return;
    auto& picture = *active_;
    auto& next = picture.packets[picture.next];
    const auto target = active_at_+next.not_before_offset_us;
    if (now < target) return;
    auto& bytes = next.bytes;
    bytes[0] = static_cast<std::uint8_t>(0xf0|(video_seq_>>8));
    bytes[1] = static_cast<std::uint8_t>(video_seq_);
    if (!last_picture_) bytes[2] |= 0x80;
    for (unsigned i = 0; i < 4; ++i)
        bytes[4+i] = static_cast<std::uint8_t>(active_stamp_>>(24-i*8));
    if (!sink.TrySend(MediaPlane::Video,epoch_,bytes,
        std::min(target+VideoSlack,active_at_+next.deadline_offset_us))) {
        DropVideo();
        return;
    }
    AdvanceSequence(video_seq_);
    if (++picture.next == picture.packets.size()) {
        last_picture_ = picture.id;
        active_.reset();
    }
}

std::optional<std::uint64_t> MediaSender::Pump(std::uint64_t now, const RadioClock& clock,
                                             MediaSink& sink) {
    if (!epoch_) return std::nullopt;
    const auto stamp = clock.At(now);
    if (now < last_now_ || now > UINT64_MAX-100000 || !stamp ||
        stamp->radio_epoch != epoch_ || stamp->uncertainty_us > MaxClockUncertainty) {
        Stop();
        return std::nullopt;
    }
    last_now_ = now;
    PumpAudio(now,*stamp,sink);
    PumpFormat(now,*stamp,sink);
    PumpVideo(now,sink);
    auto wake = std::min(audio_at_,format_at_);
    if (slot_) wake = std::min(wake,slot_->start);
    if (active_) wake = std::min(wake,active_at_+active_->packets[active_->next].not_before_offset_us);
    return std::max(now,wake);
}
}
