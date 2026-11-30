// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "bridge_wire.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

struct gp_media_feedback;
namespace gamepad {
class ByteTransport {
public:
    virtual ~ByteTransport() = default;
    virtual bool Write(std::span<const uint8_t> data, uint32_t timeoutMs) = 0;
    // Zero is a timeout, negative is a closed/failed transport.
    virtual int Read(std::span<uint8_t> data, uint32_t timeoutMs) = 0;
};
enum class HostState { Closed, Ready, Pairing, Failed };
enum class MediaFeedbackResult { Unavailable, Waiting, Snapshot, Failed };
enum class MediaClockResult { Unavailable, Retry, Sample, Failed };
struct MediaClockProbe { uint64_t sent_us,received_us; uint32_t tsf_low,epoch; };
struct HostTimeSource {
    void* context{};
    uint64_t (*read_us)(void*){};
    uint64_t Now() const;
};
struct MediaSessionId {
    uint32_t token, epoch;
    bool operator==(const MediaSessionId&) const = default;
};
class HostProtocol {
public:
    static constexpr uint64_t MediaClockMaxRoundTripUs=3000;
    explicit HostProtocol(ByteTransport& transport) : transport_(transport) {}
    ~HostProtocol() { gp_decoder_clear(&decoder_); gp_clear(reply_.data(), reply_.size()); }
    // Independent read-only diagnostic. Does not start a normal host session.
    static bool CheckCompositeBench(ByteTransport& transport, uint32_t challenge, uint32_t unit, std::string& error);
    bool Connect(uint32_t token);
    bool Ping();
    bool Pair();
    bool Release();
    // Serialize on the CDC worker; use Ping independently to renew the lease.
    MediaFeedbackResult ReadMediaFeedback(gp_media_feedback& out);
    MediaClockResult ReadMediaClock(MediaClockProbe& out,const HostTimeSource& time);
    // Identifies the accepted request, not proof of association or media readiness.
    std::optional<MediaSessionId> MediaSession() const;
    HostState State() const { return state_; }
    bool CanPair() const { return state_ == HostState::Ready && canPair_; }
    uint32_t Capabilities() const { return capabilities_; }
    const std::string& Error() const { return error_; }
private:
    enum class ExchangeResult { Reply, Rejected, Timeout, Failed };
    ExchangeResult ExchangeRaw(uint8_t command,uint8_t reply,std::span<const uint8_t> payload,
        uint32_t write_ms,uint32_t read_ms,uint32_t slice_ms);
    bool Exchange(uint8_t command, uint8_t reply, std::span<const uint8_t> payload = {});
    bool Fail(const char* message);
    static void Receive(void* context, const gp_frame* frame);
    ByteTransport& transport_;
    gp_decoder decoder_{};
    std::array<uint8_t, GP_WIRE_PAYLOAD> reply_{};
    uint32_t token_{}, request_{}, capabilities_{}, pairEpoch_{};
    uint16_t replySize_{};
    uint8_t expected_{}, receivedType_{};
    HostState state_{HostState::Closed};
    bool received_{}, canPair_{};
    std::string error_;
};
}
