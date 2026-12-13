// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <string_view>
#include <vector>

namespace gamepad::ally {
using Bytes=std::vector<std::uint8_t>;
using Key=std::array<std::uint8_t,16>;
enum class Type : std::uint8_t { Challenge=1, Proof, Ready, Video, Audio, Input, Ping, Pong, Microphone, VideoRefresh,
    Amiibo, AmiiboResult, Figure, CameraOffer, CameraWant, CameraFrame, HostMode, BottomScreen,
    FigureWriteCaps, WritableFigure, FigureSaved, FigureMove, PortalWatch, PortalColors, StreamState, MicWant, NfcWant, PhysicalAmiibo,
    IrLease, IrState, IrRequest, IrReply, PhysicalAmiiboWrite, PhysicalAmiiboWritten };
#ifdef CEMUX_ALLY_CLEAN_MIC
constexpr std::uint16_t Port=45874;
#else
constexpr std::uint16_t Port=45873;
#endif
constexpr std::size_t PcmBytes=416*4, ReportBytes=128;
constexpr unsigned BottomWidth=320, BottomHeight=240, BottomBytes=BottomWidth*BottomHeight*4;
constexpr std::uint8_t AzaharHostMode=1;
std::uint64_t Now();
Key ParseKey(std::string_view);
std::string Env(const char*);
void Put64(std::uint8_t*,std::uint64_t);
std::uint64_t Get64(const std::uint8_t*);
std::array<std::uint8_t,32> Proof(Key,std::span<const std::uint8_t>,std::uint8_t role);
bool Same(std::span<const std::uint8_t>,std::span<const std::uint8_t>);
Bytes SignedFigure(Key,const Key& nonce,Type,std::span<const std::uint8_t>);
bool VerifyFigure(Key,const Key& nonce,Type,std::span<const std::uint8_t>);

class Sockets {
public:
    Sockets();
    ~Sockets();
    Sockets(const Sockets&)=delete;
    Sockets& operator=(const Sockets&)=delete;
};
class Peer {
public:
    using Handler=std::function<bool(Type,std::span<const std::uint8_t>)>;
    Peer()=default;
    ~Peer() { Close(); }
    Peer(const Peer&)=delete;
    Peer& operator=(const Peer&)=delete;
    bool Connect(const std::string& ip);
    void Attach(std::uintptr_t socket);
    void Close() noexcept;
    bool Open() const noexcept { return socket_!=Invalid; }
    bool SameComputer() const noexcept;
    bool Poll(const Handler&,unsigned message_budget=32);
    bool Queue(Type,std::span<const std::uint8_t>);
    bool QueueMedia(Type,std::span<const std::uint8_t>);
    bool QueueCamera(std::span<const std::uint8_t>);
    bool SendStalled() const { return send_stalled_; }
private:
    static constexpr auto Invalid=static_cast<std::uintptr_t>(-1);
    struct Pending { Bytes bytes; std::uint64_t at; };
    std::uintptr_t socket_{Invalid};
    std::deque<Pending> output_;
    Bytes input_;
    std::size_t pending_{},sent_{};
    std::uint64_t send_progress_{};
    bool send_stalled_{};
    bool Flush();
};
class Host {
public:
    Host(const std::string& ip,Key key,std::uint8_t writable_families=0,std::uint8_t features=0);
    ~Host();
    Host(const Host&)=delete;
    Host& operator=(const Host&)=delete;
    void Poll(bool allow_accept);
    bool Ready() const { return peer_.Open() && authenticated_; }
    bool LocalFrameNonce(Key& token) const {
        if(!Ready()||!peer_.SameComputer())return false;
        token=nonce_;return true;
    }
    void Drop();
    bool Publish(Type,std::span<const std::uint8_t>);
    Bytes TakeInput();
    unsigned Connections() const { return connections_; }
    unsigned Denied() const { return denied_; }
    unsigned DroppedVideo() const { return dropped_video_; }
    unsigned DroppedAudio() const { return dropped_audio_; }
    unsigned InputTimeouts() const { return input_timeouts_; }
    unsigned SendStalls() const { return send_stalls_; }
    unsigned PeerCloses() const { return peer_closes_; }
    unsigned RefreshRequests() const { return refresh_requests_; }
    std::uint64_t PeakInputGap() const { return peak_input_gap_; }
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    unsigned InputGaps30() const { return input_gaps_30_; }
    unsigned InputGaps120() const { return input_gaps_120_; }
#endif
    unsigned TestDelayedPongs() const { return test_pongs_; }
    unsigned TestDroppedFrames() const { return test_frames_; }
#ifdef CEMUX_ALLY_CLEAN_MIC
    unsigned MicPackets() const { return mic_packets_; }
    unsigned MicPeak() const { return mic_peak_; }
#endif
private:
#ifdef CEMUX_ALLY_CLEAN_MIC
    unsigned mic_packets_{},mic_peak_{};
#endif
    Sockets sockets_;
    std::uintptr_t listen_{static_cast<std::uintptr_t>(-1)};
    Peer peer_;
    const Key key_;
    const std::uint8_t writable_families_;
    const std::uint8_t features_;
    bool write_caps_sent_{};
    std::uint64_t last_mount_id_{};
    std::uint64_t last_move_id_{};
    bool portal_watch_{};
    std::uint64_t portal_colors_due_{};
    std::array<std::uint8_t,10> portal_colors_{};
    Key nonce_{};
    Bytes input_;
    bool authenticated_{},refresh_video_{};
    bool nfc_demand_supported_{};std::uint64_t nfc_demand_due_{};
    bool nfc_write_supported_{};
    bool ir_supported_{};std::uint64_t ir_lease_due_{};
    bool capture_demand_supported_{};int microphone_wanted_=-1;
    std::uint64_t microphone_demand_due_{},camera_demand_due_{};
#ifdef CEMUX_ALLY_CAMERA
    bool camera_offered_{},camera_wanted_{};
    const bool camera_test_;
#endif
    std::uint64_t opened_{},last_input_{};
    unsigned connections_{},denied_{};
    unsigned dropped_video_{},dropped_audio_{},input_timeouts_{},send_stalls_{},peer_closes_{};
    unsigned refresh_requests_{};
    std::uint64_t peak_input_gap_{};
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    unsigned input_gaps_30_{},input_gaps_120_{};
#endif
    const bool test_recovery_;
    std::uint64_t test_pong_due_{};
    std::array<std::uint8_t,8> test_pong_{};
    unsigned test_pongs_{},test_frames_{},video_attempts_{};
};
}
