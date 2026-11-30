// SPDX-License-Identifier: GPL-2.0-only
#include "LiveDrcPreview.h"
#ifdef CEMUX_PRIVATE_DRC_ALLY
#include "AllyLan.h"
#include "LinkAmiibo.h"
#include "LinkMic.h"
#ifdef CEMUX_ALLY_CAMERA
#include "LinkCamera.h"
#endif
#endif
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
#include "CafePadHomeStream.h"
#include <mmsystem.h>
#endif
#ifdef CEMUX_PRIVATE_DRC_BIDI
#include "LiveDrcInput.h"
#endif
#include "NativeVideoJob.h"
#include "PrivateBridgeSession.h"
#include "firmware/bridge_control.h"
#include "firmware/media_egress.h"
#include "media_feedback_wire.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace gamepad {
namespace {
constexpr std::uint32_t Token=0x44524350;
constexpr std::uint64_t SourceAgeUs=40000, SchedulerLagUs=500000;
constexpr unsigned AxSamples=144*2;
constexpr unsigned PacketSamples=MediaSender::AudioSamples;
constexpr unsigned PcmBytes=PacketSamples*2;
struct AudioTap {
    std::mutex lock;
    std::array<std::int16_t,PacketSamples*4> ring{};
    std::size_t head{},count{};
    unsigned accepted{},overruns{},queued{};
    std::atomic_bool active{};
    bool claimed{};
    void Start() {
        std::lock_guard guard(lock);
        if (claimed) throw std::logic_error("GamePad audio tap already in use");
        head=count=0; accepted=overruns=queued=0;
        claimed=true;
        active=true;
    }
    void Stop(bool release) {
        std::lock_guard guard(lock);
        active=false;
        head=count=0;
        if (release) claimed=false;
    }
    void Resume() {
        std::lock_guard guard(lock);
        if (claimed) active=true;
    }
    void Submit(std::span<const std::int16_t> pcm) noexcept {
        if (pcm.size()!=AxSamples || !active) return;
        std::unique_lock guard(lock,std::try_to_lock);
        if (!guard || !active) return;
        if (count+pcm.size()>ring.size()) {
            head=(head+AxSamples)%ring.size(); count-=AxSamples; ++overruns;
        }
        auto tail=(head+count)%ring.size();
        for (const auto s:pcm) { ring[tail]=s; tail=(tail+1)%ring.size(); }
        count+=pcm.size(); ++accepted;
    }
    void Feed(MediaWorker& worker) {
        if (!worker.WantsLiveAudio()) return;
        std::unique_lock guard(lock,std::try_to_lock);
        if (!guard || count<PacketSamples) return;
        std::array<std::int16_t,PacketSamples> pcm;
        for (std::size_t i=0;i<pcm.size();++i) pcm[i]=ring[(head+i)%ring.size()];
        if (worker.QueueAudio(pcm)) {
            head=(head+pcm.size())%ring.size(); count-=pcm.size(); ++queued;
        }
    }
};
// The AX tap never owns a preview pointer. Shutdown can safely race with a producer.
AudioTap s_audio;
struct AudioLease {
    const bool enabled;
    explicit AudioLease(bool use_audio):enabled(use_audio) { if (enabled) s_audio.Start(); }
    ~AudioLease() { if (enabled) s_audio.Stop(true); }
};

struct Source final : BridgeMediaSource {
    using Pixels=std::array<std::uint8_t,drh_record::PictureBytes>;
    struct Frame { Pixels pixels; std::uint64_t captured; };
    struct Job { Frame frame; VideoEncodeTicket ticket; };
    std::mutex lock;
    std::condition_variable ready;
    std::optional<Frame> input;
    std::optional<Job> job;
    std::optional<NativeVideoResult> result;
    std::atomic_bool stopped{}, failed{};
    std::atomic_uint accepted{}, queued{}, skipped{};
    bool encoding{};
    const bool audio;
    const bool bidirectional;
    const bool latest_frame;
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    home_stream::Channel audioRoute;
    unsigned appletAudioBlocks{}, appletAudioNonzero{}, appletDrcNonzero{}, routeDrcSeen{};
#endif
    std::thread encoder{[this]{Encode();}};
    Source(bool use_audio,bool bidi,bool latest):audio(use_audio),bidirectional(bidi),latest_frame(latest) {}
    ~Source() {
        { std::lock_guard guard(lock); stopped=true; }
        ready.notify_one(); encoder.join();
    }
    bool Submit(std::span<const std::uint8_t> pixels,std::uint64_t stamp) {
        if (pixels.size()!=drh_record::PictureBytes) return false;
        std::unique_lock guard(lock,std::try_to_lock);
        if (!guard || stopped || failed || (input && !latest_frame)) { ++skipped; return false; }
        if (input) ++skipped;
        auto& frame=input?*input:input.emplace();
        std::copy(pixels.begin(),pixels.end(),frame.pixels.begin());
        frame.captured=stamp;
        ++accepted;
        return true;
    }
    void Feed(MediaWorker& worker,std::uint64_t now) override {
        if (failed) throw std::runtime_error("Live encoder failed");
        if (audio) {
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
            const auto route=home_stream::host.load();
            if (route!=audioRoute) {
                s_audio.Stop(false); s_audio.Resume(); audioRoute=route; routeDrcSeen=0;
            }
            if (route) {
                const auto drc=route->view->drcNonzero.load(std::memory_order_relaxed);
                appletDrcNonzero+=drc-routeDrcSeen;
                routeDrcSeen=drc;
                std::array<std::int16_t,home_stream::Shared::AudioSamples> pcm;
                while (route->view->ReadAudio(pcm)) {
                    ++appletAudioBlocks;
                    appletAudioNonzero+=std::any_of(pcm.begin(),pcm.end(),[](auto sample){return sample!=0;});
                    s_audio.Submit(pcm);
                }
            }
#endif
            s_audio.Feed(worker);
        }
#ifdef CEMUX_PRIVATE_DRC_BIDI
        if (bidirectional) worker.SetRumble(live_input::MotorOn(),now,20000);
#endif
        std::optional<NativeVideoResult> out;
        {
            std::unique_lock guard(lock,std::try_to_lock);
            if (!guard) return;
            out.swap(result);
        }
        if (out && CompleteNativeVideo(worker,*out)) ++queued;
        std::unique_lock guard(lock,std::try_to_lock);
        if (!guard || !input || encoding || job || result || input->captured>now) return;
        if (now-input->captured>SourceAgeUs) { input.reset(); ++skipped; return; }
        if (auto ticket=worker.PlanVideo(input->captured)) {
            auto& entry=job.emplace();
            entry.frame=std::move(*input); entry.ticket=*ticket; input.reset();
            guard.unlock(); ready.notify_one();
        }
    }
    void Encode() noexcept {
        try {
            std::unique_ptr<DrhEncoder> codec;
            std::optional<MediaSessionId> identity;
            std::uint64_t clean_at{};
            auto working=std::make_unique<Job>();
            for (;;) {
                {
                    std::unique_lock guard(lock);
                    ready.wait(guard,[&]{return stopped || job.has_value();});
                    if (stopped) return;
                    *working=std::move(*job); job.reset(); encoding=true;
                }
                if (identity!=working->ticket.session) {
#ifdef CEMUX_PRIVATE_DRC_ALLY
                    codec=std::make_unique<DrhEncoder>(26);
#else
                    codec=std::make_unique<DrhEncoder>();
#endif
                    identity=working->ticket.session;
                    clean_at=0;
                }
                bool refresh=false;
#ifdef CEMUX_PRIVATE_DRC_ALLY
                const auto stamp=working->ticket.captured_us;
                refresh=!clean_at || stamp<clean_at || stamp-clean_at>=1000000;
#endif
                auto coded=EncodeNativeVideo(*codec,working->ticket,working->frame.pixels,refresh);
                if (coded.coded.record.idr) clean_at=working->ticket.captured_us;
                { std::lock_guard guard(lock); result.emplace(std::move(coded)); encoding=false; }
            }
        } catch (...) { failed=true; }
    }
};

constexpr std::array<std::uint8_t,24> AnnexParameters{0,0,0,1,0x67,0x64,0,0x20,0xac,0x2b,0x40,0x6c,
    0x1e,0xf3,0x68,0,0,0,1,0x68,0xee,6,0x0c,0xe8};
template<class Emit>
void AnnexPicture(bool idr,unsigned& index,std::span<const std::uint8_t> bytes,Emit put) {
    if (idr) index=0;
    const auto header=idr?0x25b804ffu:0x21e003ffu|((index&255u)<<13);
    put(0); put(0); put(0); put(1);
    unsigned zeros=0;
    const auto emit=[&](std::uint8_t b) {
        if (zeros==2 && b<=3) { put(3); zeros=0; }
        put(b); zeros=b?0:zeros+1;
    };
    for (unsigned i=0;i<4;++i) emit(static_cast<std::uint8_t>(header>>(24-8*i)));
    for (const auto b:bytes) emit(b);
    ++index;
}

struct Target {
    struct Picture { bool idr{}; std::vector<std::uint8_t> bytes; std::uint64_t wall_us{},stamp_us{}; };
    struct AudioPacket { std::uint64_t stamp_us; std::array<std::uint8_t,PcmBytes> pcm; };
    explicit Target(unsigned n,bool audio,bool faults):limit(n),game_audio(audio),fault_recovery(faults) { pictures.reserve(n); }
    const unsigned limit;
    unsigned boundary{limit};
    const bool game_audio;
    const bool fault_recovery;
    std::vector<Picture> pictures;
    std::vector<AudioPacket> pcm;
    Picture current;
    gp_media_egress egress{};
    gp_control control{};
    std::uint64_t now{}, pair_at{};
    std::size_t picture_bytes{};
    std::atomic_uint received{};
    unsigned audio{}, clocks{}, waiting{}, releases{}, rumble_packets{};
    std::array<unsigned,2> segment_audio{},segment_rumble{};
    unsigned leg{};
    std::uint64_t video_lost_at{}, video_recovery_us{}, clock_test_at{}, clock_reset_at{}, reconnect_us{};
    unsigned lost_frame_index{}, audio_at_loss{}, audio_during_loss{}, post_reset_transfers{};
    std::uint32_t clock_offset{};
    bool recovery_open{}, clock_fault_confirmed{};
    bool bad{};
#ifdef CEMUX_PRIVATE_DRC_ALLY
    ally::Host* host{};
    unsigned annex_index{};
#endif
    std::uint32_t ClockLow() const {
        // A modest 200 ppm drift plus a discontinuity, both in the simulated radio only.
        return static_cast<std::uint32_t>(now+(fault_recovery?now/5000:0))+clock_offset;
    }
    bool InRevokedLeg() const { return !leg && clock_reset_at!=0; }
    std::uint64_t MediaStamp(std::uint32_t tsf) const {
        const auto lag=ClockLow()-tsf;
        if (lag>50000 || lag>now) throw std::runtime_error("Invalid simulated media timestamp");
        return now-lag;
    }
    const gp_media_egress_ops ops{this,
        [](void* p,std::uint32_t token,std::uint32_t epoch)->int {
            const auto& t=*static_cast<Target*>(p);
            return t.control.state==GP_RADIO_PAIRED && token==t.control.token && epoch==t.control.radio_epoch;
        },
        [](void* p,std::uint32_t* value) { *value=static_cast<Target*>(p)->ClockLow(); return 0; },
        [](void* p,std::uint16_t port,const gp_media_view* view) {
            return static_cast<Target*>(p)->Accept(port,*view);
        }};
    int Accept(std::uint16_t port,const gp_media_view& v) noexcept {
        try {
            if (clocks<2 || !waiting || port!=(v.plane==GP_MEDIA_VIDEO?GP_MEDIA_VIDEO_PORT:GP_MEDIA_AUDIO_PORT))
                throw std::runtime_error("Media escaped the live simulation gate");
            if (v.plane==GP_MEDIA_AUDIO) {
                ++audio;
                if (v.size==PcmBytes+8) {
                    ++segment_audio[leg];
                    if (v.bytes[0]&8u) { ++rumble_packets; ++segment_rumble[leg]; }
                }
#ifdef CEMUX_PRIVATE_DRC_ALLY
                if (host) {
                    static_assert(PcmBytes==ally::PcmBytes);
                    if (v.size!=PcmBytes+8) throw std::runtime_error("Invalid LAN PCM");
                    std::array<std::uint8_t,PcmBytes+1> packet;
                    packet[0]=v.bytes[0]&8u;
                    std::copy_n(v.bytes+8,PcmBytes,packet.begin()+1);
                    host->Publish(ally::Type::Audio,packet);
                    return 1; // Socket failure is handled at the session boundary.
                }
#endif
                if (game_audio) {
                    if (v.size!=PcmBytes+8 || pcm.size()>=16384) throw std::runtime_error("Invalid live ASTRM PCM");
                    auto& packet=pcm.emplace_back();
                    packet.stamp_us=MediaStamp(gp_u32(v.bytes+4));
                    std::copy_n(v.bytes+8,PcmBytes,packet.pcm.begin());
                }
                return 1;
            }
            if (v.plane!=GP_MEDIA_VIDEO || pictures.size()==boundary) return 1;
            if (v.bytes[2]&0x40u) {
                const bool idr=v.bytes[8]==0x80u;
                if (fault_recovery && leg && !video_lost_at && pictures.size()>=limit*3/4 && !idr) {
                    // Refuse one video datagram; real egress reports loss and requests a new IDR.
                    video_lost_at=now; audio_at_loss=segment_audio[leg];
                    lost_frame_index=static_cast<unsigned>(pictures.size())+1;
                    current={};
                    return 0;
                }
                if (video_lost_at && !video_recovery_us) {
                    if (!idr || !(v.bytes[2]&0x80u)) throw std::runtime_error("Video resumed without an initialization IDR");
                    recovery_open=true;
                }
                current.bytes.clear(); current.idr=idr;
                current.stamp_us=MediaStamp(std::uint32_t(v.bytes[4])<<24 | std::uint32_t(v.bytes[5])<<16 |
                    std::uint32_t(v.bytes[6])<<8 | v.bytes[7]);
            }
            if (v.size<=16 || current.bytes.size()+v.size-16>drh_record::MaxEncodedBytes)
                throw std::runtime_error("Oversized native picture");
            current.bytes.insert(current.bytes.end(),v.bytes+16,v.bytes+v.size);
            if (v.bytes[2]&0x10u) {
#ifdef CEMUX_PRIVATE_DRC_ALLY
                if (host) {
                    if (!annex_index && !current.idr) { current={}; return 0; }
                    ally::Bytes packet(9);
                    packet.reserve(9+AnnexParameters.size()+current.bytes.size()+64);
                    ally::Put64(packet.data(),received.load());
                    packet[8]=current.idr?1:0;
                    if (current.idr) packet.insert(packet.end(),AnnexParameters.begin(),AnnexParameters.end());
                    AnnexPicture(current.idr,annex_index,current.bytes,[&](std::uint8_t byte){packet.push_back(byte);});
                    if (!host->Publish(ally::Type::Video,packet)) {
                        annex_index=0; current={};
                        return 0; // Ask the existing media recovery path for a fresh IDR.
                    }
                    ++received;
                    current={};
                    return 1;
                }
#endif
                picture_bytes+=current.bytes.size();
                if (picture_bytes>48*1024*1024 || ((pictures.empty() || (leg && pictures.size()==limit/2)) && !current.idr))
                    throw std::runtime_error("Invalid live receiver state");
                current.wall_us=HostTimeSource{}.Now();
                if (fault_recovery && leg && pictures.size()==limit/2) reconnect_us=now-clock_reset_at;
                if (recovery_open) {
                    recovery_open=false; video_recovery_us=now-video_lost_at;
                    audio_during_loss=segment_audio[leg]-audio_at_loss;
                }
                pictures.push_back(std::move(current));
                current={};
                received=static_cast<unsigned>(pictures.size());
            }
            return 1;
        } catch (...) { bad=true; return 0; }
    }
};

struct SimControl final : ByteTransport {
    Target& target;
    gp_decoder decoder{};
    std::array<std::uint8_t,GP_WIRE_CAPACITY> reply{};
    std::size_t size{}, offset{};
    explicit SimControl(Target& t):target(t) {
        auto& c=t.control;
        gp_control_init(&c,[](void* p,const gp_frame* f){static_cast<SimControl*>(p)->Reply(*f);},this);
        c.usb_configured=1;
        c.radio.capabilities=GP_CAP_SEEDED_PAIR|GP_CAP_MEDIA_FEEDBACK|GP_CAP_MEDIA_CLOCK;
        c.radio.context=&t;
        c.radio.pair_seeded=[](void* p,std::uint32_t token,std::uint32_t epoch,const std::uint8_t*) {
            auto& t=*static_cast<Target*>(p); t.pair_at=t.now+80000;
            return gp_media_egress_start(&t.egress,token,epoch)?0:-1;
        };
        c.radio.read_tsf=[](void* p,std::uint32_t* low) {
            auto& t=*static_cast<Target*>(p);
            if (t.fault_recovery && !t.leg && t.clock_test_at && !t.clock_reset_at) {
                t.clock_reset_at=t.now;
                t.clock_offset-=1u<<20;
            }
            ++t.clocks; *low=t.ClockLow(); return 0;
        };
        c.radio.stop=[](void* p) {
            auto& t=*static_cast<Target*>(p); ++t.releases; return 0;
        };
    }
    void Reply(const gp_frame& f) { offset=0; size=gp_encode(reply.data(),reply.size(),&f); }
    bool Write(std::span<const std::uint8_t> b,std::uint32_t) override {
        offset=size=0;
        gp_decode(&decoder,b.data(),b.size(),[](void* p,const gp_frame* f) {
            auto& self=*static_cast<SimControl*>(p); auto& t=self.target; auto& c=t.control;
            if (gp_control_tick(&c,static_cast<std::uint32_t>(t.now/1000))<0) { t.bad=true; return; }
            if (c.state==GP_RADIO_PAIRING && t.now>=t.pair_at && gp_control_radio_paired_epoch(&c,c.token,c.radio_epoch))
                { t.bad=true; return; }
            if (f->type!=GP_MEDIA_FEEDBACK_QUERY) { gp_control_message(&c,f); return; }
            if (!f->token || f->token!=c.token || !c.radio_epoch) { t.bad=true; return; }
            std::array<std::uint8_t,GP_MEDIA_FEEDBACK_SIZE> payload{};
            gp_put32(payload.data(),c.radio_epoch);
            if (c.state==GP_RADIO_PAIRED) {
                const auto feedback=gp_media_egress_feedback(&t.egress);
                gp_put32(payload.data()+4,feedback.refresh_generation);
                payload[8]=static_cast<std::uint8_t>(feedback.fault?GP_MEDIA_FAULT:GP_MEDIA_STREAMING);
            } else ++t.waiting;
            self.Reply({GP_MEDIA_FEEDBACK_REPLY,f->token,f->request,payload.data(),GP_MEDIA_FEEDBACK_SIZE});
        },this);
        return size!=0;
    }
    int Read(std::span<std::uint8_t> b,std::uint32_t) override {
        const auto n=std::min({size-offset,b.size(),std::size_t{7}});
        if (!n) return -1;
        std::copy_n(reply.data()+offset,n,b.begin()); offset+=n; return static_cast<int>(n);
    }
};

struct SimTransfer final : MediaTransfer {
    Target& target;
    std::span<const std::uint8_t> bytes;
    explicit SimTransfer(Target& t):target(t) {}
    bool Start(std::span<const std::uint8_t> b) noexcept override {
        if (target.InRevokedLeg()) { ++target.post_reset_transfers; return false; }
        if (!bytes.empty() || b.empty() || target.clocks<2) return false;
        bytes=b; return true;
    }
    MediaTransferResult Poll() noexcept override {
        const auto b=std::exchange(bytes,{});
        if (b.empty()) return {MediaTransferResult::Failed};
        if (target.InRevokedLeg()) { ++target.post_reset_transfers; return {MediaTransferResult::Failed}; }
        for (std::size_t i=0;i<b.size();) {
            const auto n=std::min(b.size()-i,std::size_t{137});
            if (!gp_media_egress_feed(&target.egress,&target.ops,b.data()+i,n)) target.bad=true;
            i+=n;
        }
        if (gp_media_egress_poll(&target.egress,&target.ops)<0) target.bad=true;
        return {MediaTransferResult::Complete,b.size()};
    }
    void Cancel() noexcept override { bytes={}; }
};

void WriteAnnex(std::ostream& out,std::span<const Target::Picture> pictures) {
    out.write(reinterpret_cast<const char*>(AnnexParameters.data()),AnnexParameters.size());
    unsigned index=0;
    for (const auto& picture:pictures)
        AnnexPicture(picture.idr,index,picture.bytes,[&](auto byte){out.put(static_cast<char>(byte));});
}

void SaveAlignedAudio(const Target& t,std::span<const Target::Picture> pictures,const std::filesystem::path& dir,std::ostream& stats) {
    const auto start=pictures.front().stamp_us, end=pictures.back().stamp_us;
    if (end<=start || end-start>100000000 || t.pcm.empty() || t.pcm.front().stamp_us>start)
        throw std::runtime_error("Live audio did not span the video start");
    const auto frames=static_cast<std::size_t>(((end-start)*pictures.size()*48u/
        (pictures.size()-1)+500u)/1000u);
    std::vector<std::uint8_t> audio(frames*4);
    std::vector<bool> covered(frames);
    for (const auto& packet:t.pcm) {
        const auto delta=static_cast<std::int64_t>(packet.stamp_us)-static_cast<std::int64_t>(start);
        const auto first=(delta*48+(delta>=0?500:-500))/1000;
        for (unsigned i=0;i<PacketSamples/2;++i) {
            const auto f=first+i;
            if (f<0 || static_cast<std::size_t>(f)>=frames) continue;
            std::copy_n(packet.pcm.begin()+i*4,4,audio.begin()+f*4);
            covered[static_cast<std::size_t>(f)]=true;
        }
    }
    unsigned nonzero=0, stereo=0;
    for (std::size_t i=0;i<audio.size();i+=4) {
        const auto left=gp_u16(audio.data()+i),right=gp_u16(audio.data()+i+2);
        nonzero+=left||right;
        stereo+=left!=right;
    }
    const auto missing=std::count(covered.begin(),covered.end(),false);
    if (nonzero<frames/8 || missing>static_cast<std::ptrdiff_t>(frames/40))
        throw std::runtime_error("Live GamePad audio is silent or incomplete: nonzero="+
            std::to_string(nonzero)+", frames="+std::to_string(frames)+", missing="+std::to_string(missing));
    std::ofstream output(dir/"received.pcm",std::ios::binary);
    output.write(reinterpret_cast<const char*>(audio.data()),audio.size());
    output.close();
    if (!output) throw std::runtime_error("Live receiver PCM write failed");
    stats<<"audio_frames="<<frames<<"\naudio_nonzero_frames="<<nonzero<<"\naudio_stereo_frames="<<stereo
        <<"\naudio_timeline_missing_frames="<<missing<<"\n";
}
}

struct LiveDrcPreview::Impl {
    AudioLease audio;
#ifdef CEMUX_PRIVATE_DRC_BIDI
    struct InputLease {
        bool active;
        InputLease(bool enable,bool remote):active(enable) { if (active) live_input::Open(remote); }
        ~InputLease() { if (active) live_input::Close(); }
    } input;
#endif
    Target target;
    Source source;
    const bool bidi;
    const std::filesystem::path lan_dir;
    std::atomic_bool stop{},done{};
    bool passed{};
    std::uint64_t peak_lag{};
    unsigned audio_inputs{}, audio_queued{}, audio_overruns{}, pairs{};
    std::string failure;
    std::thread pump;
    Impl(unsigned n,bool game_audio,bool bidirectional,bool faults,const std::filesystem::path& lan):audio(game_audio),
#ifdef CEMUX_PRIVATE_DRC_BIDI
        input(bidirectional,!lan.empty()),
#endif
        target(n,game_audio,faults),source(game_audio,bidirectional,!lan.empty()),bidi(bidirectional),lan_dir(lan),
        pump([this]{Drive();}) {}
    ~Impl() { stop=true; if (pump.joinable()) pump.join(); }
    bool RunLeg(unsigned leg,unsigned network_generation=0) {
            const bool network=network_generation!=0;
            const auto token=Token+(network?network_generation:leg);
            target.leg=leg;
            target.clocks=target.waiting=0;
            target.boundary=bidi && !leg?target.limit/2:target.limit;
            target.current={};
            target.segment_audio[leg]=0;
#ifdef CEMUX_PRIVATE_DRC_ALLY
            target.annex_index=0;
            std::uint64_t next_network_poll=0;
#endif
            const HostTimeSource time{&target,[](void* p){return static_cast<Target*>(p)->now;}};
            PrivateBridgeSession session(std::make_unique<SimControl>(target),std::make_unique<SimTransfer>(target),token,time);
            auto nextControl=std::optional{HostTimeSource{}.Now()},nextMedia=nextControl;
            bool paired=false;
#ifdef CEMUX_PRIVATE_DRC_BIDI
            bool input_started=false, input_stopped=false;
            std::uint64_t start=0, nextReport=0;
#endif
            unsigned same_time=0;
            while (nextControl || nextMedia) {
                const auto due=std::min(nextControl.value_or(UINT64_MAX),nextMedia.value_or(UINT64_MAX));
                const auto wall=HostTimeSource{}.Now();
                bool disconnected=false;
#ifdef CEMUX_PRIVATE_DRC_ALLY
                if (network) {
                    if (wall>=next_network_poll) {
                        target.host->Poll(false);
                        next_network_poll=wall+1000;
                    }
                    disconnected=!target.host->Ready();
                }
#endif
                const bool at_boundary=!network && target.received==target.boundary;
                const bool expect_clock_fault=target.fault_recovery && !leg && at_boundary;
                if (expect_clock_fault && !target.clock_test_at) target.clock_test_at=due;
                if (stop || disconnected || source.failed || target.bad || (at_boundary && !expect_clock_fault) ||
                    (expect_clock_fault && due-target.clock_test_at>250000) ||
                    (wall>=due && wall-due>SchedulerLagUs) || same_time>512) {
#ifdef CEMUX_PRIVATE_DRC_BIDI
                    if (input_started && !input_stopped) { live_input::Disconnect(); input_stopped=true; }
#endif
                    session.RequestStop();
                }
                if (wall<due) {
                    std::this_thread::sleep_for(std::chrono::microseconds(due-wall));
                    continue;
                }
                peak_lag=std::max(peak_lag,wall-due);
                same_time=target.now==due?same_time+1:0;
                // Device deadlines advance at their scheduled instants, no faster than wall time.
                target.now=due;
                if (nextControl==due) nextControl=session.StepControl(due);
                if (!paired && session.Status().phase==BridgePhase::Ready) paired=session.RequestPair();
                if (nextMedia==due) nextMedia=session.StepMedia(due,&source);
#ifdef CEMUX_PRIVATE_DRC_BIDI
                const auto phase=session.Status().phase;
                if (input_started && !input_stopped && (phase==BridgePhase::Stopping || phase==BridgePhase::Fault)) {
                    live_input::Disconnect(); input_stopped=true;
                }
                if (bidi && !input_stopped && !disconnected && phase==BridgePhase::Streaming) {
                    if (!input_started) {
                        if (!live_input::Begin(token)) throw std::runtime_error("Simulated input binding failed");
                        input_started=true; start=due;
                    }
                    if (network) {
#ifdef CEMUX_PRIVATE_DRC_ALLY
                        const auto report=target.host->TakeInput();
                        if (!report.empty() && !live_input::RemoteReport(report))
                            throw std::runtime_error("LAN input report rejected");
#endif
                    } else if (due>=nextReport) {
                        const bool hold=!leg && target.received+12>=target.boundary;
                        if (!live_input::Report(due-start,hold)) throw std::runtime_error("Simulated input report rejected");
                        nextReport=due+4000;
                    }
                }
#endif
            }
            const auto status=session.Status();
            const bool clock_leg=target.fault_recovery && !leg;
            if (clock_leg) target.clock_fault_confirmed=target.clock_reset_at && !target.post_reset_transfers &&
                status.phase==BridgePhase::Fault && status.release==BridgeRelease::Confirmed && status.media_drained;
            const bool good=!target.bad && (network || (paired && target.received==target.boundary &&
                target.segment_audio[leg] && target.releases==leg+1)) &&
                (clock_leg?target.clock_fault_confirmed:status.phase==BridgePhase::Stopped) &&
                status.release==BridgeRelease::Confirmed && status.media_drained;
#ifdef CEMUX_PRIVATE_DRC_BIDI
            if (input_started) {
                if (!input_stopped) live_input::Disconnect();
                if (good && !live_input::Release()) throw std::runtime_error("Simulated input release not acknowledged");
            }
#endif
            gp_media_egress_stop(&target.egress);
            if (good) ++pairs;
            return good;
    }
#ifdef CEMUX_PRIVATE_DRC_ALLY
    bool RunAlly() {
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
        struct TimerPrecision {
            const bool active=timeBeginPeriod(1)==TIMERR_NOERROR;
            ~TimerPrecision() { if (active) timeEndPeriod(1); }
        } timer;
#endif
        constexpr std::uint8_t writable_families=
#ifdef CEMUX_ALLY_AMIIBO
            (1u<<link_amiibo::FamilyCount)-1;
#else
            0;
#endif
        ally::Host host(ally::Env("CEMUX_ALLY_BIND"),ally::ParseKey(ally::Env("CEMUX_ALLY_CODE")),writable_families,
            gamepad::link_amiibo::DimensionsPortal);
        target.host=&host;
        std::ofstream(lan_dir/"ally-listening.txt")<<ally::Port<<'\n';
        s_audio.Stop(false);
        while (!stop) {
            host.Poll(true);
            if (host.Ready()) {
                s_audio.Resume();
                if (!RunLeg(0,host.Connections())) throw std::runtime_error("LAN session did not drain");
                host.Drop();
                link_mic::HostBuffer.Clear();
                s_audio.Stop(false);
            }
            {
                std::ofstream out(lan_dir/"ally-host-stats.txt");
                out<<"lan_connections="<<host.Connections()<<"\nlan_denied="<<host.Denied()
                    <<"\nlan_sessions_released="<<pairs<<"\nlan_video_frames="<<target.received.load()
                    <<"\nlan_video_backpressure="<<host.DroppedVideo()<<"\nlan_audio_backpressure="<<host.DroppedAudio()
                    <<"\nlan_send_stalls="<<host.SendStalls()<<"\nlan_input_timeouts="<<host.InputTimeouts()
                    <<"\nlan_peer_closes="<<host.PeerCloses()<<"\nlan_peak_input_gap_us="<<host.PeakInputGap()
                    <<"\nlan_receiver_refresh_requests="<<host.RefreshRequests()
                    <<"\nlan_test_delayed_pongs="<<host.TestDelayedPongs()<<"\nlan_test_dropped_frames="<<host.TestDroppedFrames()<<'\n';
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
                out<<"lan_input_gaps_over_30ms="<<host.InputGaps30()<<"\nlan_input_gaps_over_120ms="<<host.InputGaps120()
                    <<"\nlan_home_audio_blocks="<<source.appletAudioBlocks<<"\nlan_home_audio_nonzero_blocks="<<source.appletAudioNonzero
                    <<"\nlan_home_drc_nonzero_blocks="<<source.appletDrcNonzero<<'\n';
#endif
                live_input::Save(out);
#ifdef CEMUX_ALLY_CLEAN_MIC
                out<<"lan_mic_packets="<<host.MicPackets()<<"\nlan_mic_peak="<<host.MicPeak()
                    <<"\nguest_mic_init="<<link_mic::GuestInit.load()<<"\nguest_mic_open="<<link_mic::GuestOpen.load()
                    <<"\nguest_mic_fed_blocks="<<link_mic::GuestFed.load()<<"\nguest_mic_nonzero_blocks="<<link_mic::GuestNonzero.load()
                    <<"\nguest_mic_consumed_samples="<<link_mic::GuestConsumed.load()<<'\n';
#endif
#ifdef CEMUX_ALLY_CAMERA
                out<<"lan_camera_frames="<<link_camera::FramesReceived.load()<<"\nguest_camera_copies="<<link_camera::GuestCopies.load()
                    <<"\nguest_camera_readers="<<link_camera::GuestReaders.load()<<"\nguest_camera_small_buffers="<<link_camera::GuestBadBuffers.load()<<'\n';
#endif
            }
            for (unsigned n=0;n<10 && !stop && !host.Ready();++n) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                host.Poll(true);
            }
        }
        return true;
    }
#endif
    void Drive() noexcept {
        try {
#ifdef CEMUX_PRIVATE_DRC_ALLY
            if (!lan_dir.empty()) passed=RunAlly();
            else {
#endif
            passed=RunLeg(0);
            if (passed && bidi) {
                s_audio.Stop(false);
                for (unsigned i=0;i<50 && !stop;++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
                s_audio.Resume();
                passed=!stop && RunLeg(1);
            }
#ifdef CEMUX_PRIVATE_DRC_ALLY
            }
#endif
        } catch (const std::exception& e) { failure=e.what(); passed=false; }
        catch (...) { passed=false; }
        if (audio.enabled) {
            s_audio.Stop(false);
            audio_inputs=s_audio.accepted; audio_queued=s_audio.queued; audio_overruns=s_audio.overruns;
        }
        done=true;
    }
};

LiveDrcPreview::LiveDrcPreview(unsigned limit,bool game_audio,bool bidirectional,bool faults,
                               const std::filesystem::path& lan) {
    if (!limit || limit>(bidirectional?1600u:240u) || (bidirectional && (!game_audio || limit<96 || limit%2)) ||
        (faults && !bidirectional) || (!lan.empty() && (!bidirectional || faults)))
        throw std::invalid_argument("Invalid live preview request");
    impl_=std::make_unique<Impl>(limit,game_audio,bidirectional,faults,lan);
}
LiveDrcPreview::~LiveDrcPreview()=default;
bool LiveDrcPreview::Submit(std::span<const std::uint8_t> i420,std::uint64_t stamp) {
    return !Done() && impl_->source.Submit(i420,stamp);
}
void LiveDrcPreview::SubmitGamePadAudio(std::span<const std::int16_t> pcm) noexcept {
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
    if (home_stream::host.load() || home_stream::applet.load()) return;
#endif
    s_audio.Submit(pcm);
}
unsigned LiveDrcPreview::Received() const noexcept { return impl_->target.received; }
bool LiveDrcPreview::Done() const noexcept { return impl_->done; }
void LiveDrcPreview::Save(const std::filesystem::path& dir) {
    auto& p=*impl_;
    if (!Done()) throw std::logic_error("The live media session is still running");
    if (!p.passed) throw std::runtime_error("Live simulated media did not complete or drain: received="+
        std::to_string(Received())+", target_fault="+std::to_string(p.target.bad)+
        ", encoder_fault="+std::to_string(p.source.failed.load())+", peak_lag_us="+std::to_string(p.peak_lag)+" "+p.failure);
    std::ofstream stats(dir/"live-stats.txt");
    const std::span<const Target::Picture> all(p.target.pictures);
    const auto save=[&](const std::filesystem::path& out,std::span<const Target::Picture> pictures,std::ostream& receipt) {
        std::ofstream video(out/"received.h264",std::ios::binary), times(out/"received.csv");
        WriteAnnex(video,pictures);
        times<<"picture,receiver_wall_us,idr,media_stamp_us\n";
        unsigned index=0;
        for (const auto& f:pictures) times<<++index<<','<<f.wall_us<<','<<f.idr<<','<<f.stamp_us<<'\n';
        if (p.audio.enabled) SaveAlignedAudio(p.target,pictures,out,receipt);
        video.close(); times.close();
        if (!video || !times) throw std::runtime_error("Live receiver evidence write failed");
    };
    stats<<"received="<<p.target.received<<"\nsubmitted="<<p.source.accepted<<"\nqueued="<<p.source.queued
        <<"\nskipped="<<p.source.skipped<<"\nsimulated_clock_samples="<<p.target.clocks
        <<"\nsimulated_waiting_replies="<<p.target.waiting<<"\naudio_packets="<<p.target.audio
        <<"\nmax_scheduler_lag_us="<<p.peak_lag<<"\nreleased=1\ndrained=1\n";
    if (p.audio.enabled) {
        stats<<"audio_inputs="<<p.audio_inputs<<"\naudio_queued="<<p.audio_queued<<"\naudio_overruns="<<p.audio_overruns<<'\n';
    }
    if (p.bidi) {
#ifdef CEMUX_PRIVATE_DRC_BIDI
        live_input::Save(stats);
#endif
        stats<<"paired_sessions="<<p.pairs<<"\nconfirmed_releases="<<p.target.releases
            <<"\nrumble_packets="<<p.target.rumble_packets<<"\nrumble_packets_after_reconnect="<<p.target.segment_rumble[1]<<'\n';
        if (p.target.fault_recovery) {
            stats<<"clock_drift_ppm=200\nclock_fault_confirmed="<<p.target.clock_fault_confirmed
                <<"\npost_reset_transfers="<<p.target.post_reset_transfers<<"\nclock_reconnect_us="<<p.target.reconnect_us
                <<"\nvideo_recovery_frame="<<p.target.lost_frame_index<<"\nvideo_recovery_us="<<p.target.video_recovery_us
                <<"\naudio_packets_during_video_loss="<<p.target.audio_during_loss<<'\n';
        }
        for (unsigned leg=0;leg<2;++leg) {
            const auto sub=dir/(leg?"after-reconnect":"before-disconnect");
            std::filesystem::create_directory(sub);
            std::ofstream receipt(sub/"stats.txt");
            save(sub,all.subspan(leg*(all.size()/2),all.size()/2),receipt);
            if (!receipt) throw std::runtime_error("Live segment stats write failed");
        }
    } else save(dir,all,stats);
    stats.close();
    if (!stats) throw std::runtime_error("Live receiver stats write failed");
}
}
