// SPDX-License-Identifier: MPL-2.0
#include "HostProtocol.h"
#include "composite_bench_wire.h"
#include "WindowsUsb.h"
#include "media_feedback_wire.h"
#include "firmware/media_egress.h"
#include "firmware/bridge_control.h"
#include "RadioClock.h"
#include <algorithm>
#include <chrono>
#include <limits>

namespace gamepad {
namespace {
template<size_t N> struct SecretBuffer {
    std::array<uint8_t, N> bytes{};
    ~SecretBuffer() { gp_clear(bytes.data(), bytes.size()); }
};
}
uint64_t HostTimeSource::Now() const {
    if (read_us) return read_us(context);
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
bool HostProtocol::Fail(const char* message) {
    gp_decoder_clear(&decoder_); gp_clear(reply_.data(), reply_.size());
    error_ = message; state_ = HostState::Failed; canPair_ = false; capabilities_ = pairEpoch_ = 0; return false;
}
void HostProtocol::Receive(void* context, const gp_frame* frame) {
    auto& self = *static_cast<HostProtocol*>(context);
    if (self.received_ || frame->token != self.token_ || frame->request != self.request_) return;
    if (frame->type != self.expected_ && frame->type != GP_ERROR) return;
    self.received_ = true; self.receivedType_ = frame->type; self.replySize_ = frame->size;
    if (frame->size) std::copy_n(frame->payload, frame->size, self.reply_.begin());
}
HostProtocol::ExchangeResult HostProtocol::ExchangeRaw(uint8_t command,uint8_t reply,std::span<const uint8_t> payload,
    uint32_t write_ms,uint32_t read_ms,uint32_t slice_ms) {
    const auto failed=[&](const char* message) { Fail(message); return ExchangeResult::Failed; };
    if (payload.size() > GP_WIRE_PAYLOAD) return failed("Oversized control request.");
    if (!token_ || request_ == std::numeric_limits<uint32_t>::max()) return failed("Session must be reopened.");
    ++request_; expected_ = reply; received_ = false; replySize_ = 0; receivedType_ = 0;
    SecretBuffer<GP_WIRE_CAPACITY> storage;
    auto& packet = storage.bytes;
    const gp_frame frame{command, token_, request_, payload.data(), static_cast<uint16_t>(payload.size())};
    const auto size = gp_encode(packet.data(), packet.size(), &frame);
    if (!size || !transport_.Write(std::span(packet).first(size),write_ms)) return failed("USB write failed or was cancelled.");
    gp_clear(packet.data(), packet.size());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(read_ms);
    while (!received_ && std::chrono::steady_clock::now() < deadline) {
        const int count = transport_.Read(packet,slice_ms);
        if (count < 0 || static_cast<size_t>(count) > packet.size()) return failed("USB connection lost.");
        if (count) gp_decode(&decoder_, packet.data(), static_cast<size_t>(count), Receive, this);
    }
    if (!received_) return ExchangeResult::Timeout;
    return receivedType_==GP_ERROR?ExchangeResult::Rejected:ExchangeResult::Reply;
}
bool HostProtocol::Exchange(uint8_t command,uint8_t reply,std::span<const uint8_t> payload) {
    switch (ExchangeRaw(command,reply,payload,250,900,50)) {
    case ExchangeResult::Reply: return true;
    case ExchangeResult::Timeout: return Fail("Firmware response timed out; release is not confirmed.");
    case ExchangeResult::Rejected: return Fail("Firmware rejected the request; release is not confirmed.");
    default: return false;
    }
}
bool HostProtocol::CheckCompositeBench(ByteTransport& transport, uint32_t challenge, uint32_t unit, std::string& error) {
    error.clear();
    if (!challenge || !unit) { error = "Missing bench challenge or unit."; return false; }
    HostProtocol probe(transport);
    probe.token_ = challenge;
    if (!probe.Exchange(GP_COMPOSITE_BENCH_QUERY, GP_COMPOSITE_BENCH_REPLY)) {
        error = "No valid bench response. Check the radio-disabled composite firmware and CDC interface.";
        return false;
    }
    if (probe.replySize_ != GP_COMPOSITE_BENCH_SIZE || gp_u32(probe.reply_.data()) != GP_COMPOSITE_BENCH_SIGNATURE ||
        gp_u32(probe.reply_.data() + 4) != unit) {
        error = "Bench firmware signature or unit ID did not match.";
        return false;
    }
    return true;
}
bool HostProtocol::Connect(uint32_t token) {
    if (state_ != HostState::Closed) return Fail("Close the previous transport before reconnecting.");
    if (!token) return Fail("A nonzero random session token is required.");
    token_ = token; error_.clear();
    if (!Exchange(GP_HELLO, GP_HELLO_REPLY)) return false;
    if (replySize_ != 12 || reply_[0] != GP_WIRE_VERSION || reply_[1] != 0 || reply_[2] != 1 ||
        reply_[3] > 1 || gp_u32(reply_.data() + 8) != 0x8720df22u)
        return Fail("Wrong target, protocol, USB power state, or unreleased radio.");
    capabilities_ = gp_u32(reply_.data() + 4); canPair_ = reply_[3] == 1;
    if (!canPair_ && capabilities_) return Fail("Inconsistent firmware capabilities.");
    state_ = HostState::Ready; return true;
}
bool HostProtocol::Ping() {
    if (state_ != HostState::Ready && state_ != HostState::Pairing) return false;
    if (!Exchange(GP_PING, GP_PONG)) return false;
    return replySize_ == 0 || Fail("Malformed heartbeat reply.");
}
bool HostProtocol::Pair() {
    if (!CanPair()) { error_ = "This firmware has no enabled GamePad pairing backend."; return false; }
    const bool seeded = (capabilities_ & GP_CAP_SEEDED_PAIR) != 0;
    SecretBuffer<GP_USB_SEED_BYTES> seed;
    if (seeded && !GeneratePairSeed(seed.bytes)) return Fail("Windows secure seed generation failed.");
    if (!Exchange(GP_PAIR, GP_PAIR_REPLY, seeded ? std::span<const uint8_t>(seed.bytes) : std::span<const uint8_t>{})) return false;
    if (replySize_ != (seeded ? 4 : 0) || (seeded && !gp_u32(reply_.data()))) return Fail("Malformed pairing reply.");
    pairEpoch_ = seeded ? gp_u32(reply_.data()) : 0;
    state_ = HostState::Pairing; return true; // Acceptance is not proof of a paired GamePad.
}
std::optional<MediaSessionId> HostProtocol::MediaSession() const {
    if (state_ != HostState::Pairing || !pairEpoch_ || !(capabilities_ & GP_CAP_MEDIA_FEEDBACK)) return {};
    return MediaSessionId{token_, pairEpoch_};
}
MediaFeedbackResult HostProtocol::ReadMediaFeedback(gp_media_feedback& out) {
    out = {};
    if (state_ == HostState::Failed) return MediaFeedbackResult::Failed;
    if (!MediaSession()) return MediaFeedbackResult::Unavailable;
    if (!Exchange(GP_MEDIA_FEEDBACK_QUERY, GP_MEDIA_FEEDBACK_REPLY)) return MediaFeedbackResult::Failed;
    if (replySize_ != GP_MEDIA_FEEDBACK_SIZE || gp_u32(reply_.data()) != pairEpoch_ ||
        reply_[8] > GP_MEDIA_FAULT || reply_[9] || reply_[10] || reply_[11] ||
        (reply_[8] == GP_MEDIA_WAITING && gp_u32(reply_.data()+4))) {
        Fail("Malformed or wrong-session media feedback.");
        return MediaFeedbackResult::Failed;
    }
    if (reply_[8] == GP_MEDIA_WAITING) return MediaFeedbackResult::Waiting;
    out = {token_, pairEpoch_, gp_u32(reply_.data()+4), static_cast<uint8_t>(reply_[8] == GP_MEDIA_FAULT)};
    return MediaFeedbackResult::Snapshot;
}
MediaClockResult HostProtocol::ReadMediaClock(MediaClockProbe& out,const HostTimeSource& time) {
    out={};
    if (state_==HostState::Failed) return MediaClockResult::Failed;
    if (!MediaSession() || !(capabilities_&GP_CAP_MEDIA_CLOCK)) return MediaClockResult::Unavailable;
    const auto sent=time.Now();
    const auto result=ExchangeRaw(GP_CLOCK_QUERY,GP_CLOCK_REPLY,{},8,8,2);
    const auto received=time.Now();
    if (result==ExchangeResult::Timeout || (result==ExchangeResult::Rejected &&
        replySize_==1 && reply_[0]==GP_CLOCK_NOT_READY)) return MediaClockResult::Retry;
    if (result==ExchangeResult::Failed) return MediaClockResult::Failed;
    if (result!=ExchangeResult::Reply || replySize_!=8 || gp_u32(reply_.data()+4)!=pairEpoch_) {
        Fail("Malformed or wrong-session radio clock reply.");
        return MediaClockResult::Failed;
    }
    // Keep headroom below the media sender's uncertainty ceiling as this probe ages.
    static_assert(MediaClockMaxRoundTripUs<=RadioClock::MaxRoundTripUs);
    if (received<sent || received-sent>MediaClockMaxRoundTripUs) return MediaClockResult::Retry;
    out={sent,received,gp_u32(reply_.data()),pairEpoch_};
    return MediaClockResult::Sample;
}
bool HostProtocol::Release() {
    if (state_ != HostState::Ready && state_ != HostState::Pairing) return false;
    if (!Exchange(GP_DISCONNECT, GP_RELEASED)) return false;
    if (replySize_ != 0) return Fail("Malformed release acknowledgement.");
    state_ = HostState::Closed; token_ = 0; canPair_ = false; capabilities_ = pairEpoch_ = 0; return true;
}
}
