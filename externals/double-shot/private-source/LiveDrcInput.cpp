// SPDX-License-Identifier: GPL-2.0-only
#include "LiveDrcInput.h"
#include "LinkButtons.h"
#include "Session.h"
#include "bridge_wire.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <ostream>
#include <stdexcept>
#include <string_view>

namespace gamepad::live_input {
namespace {
constexpr std::uint32_t A=0x8000, B=0x4000, Y=0x1000, Plus=0x0008, ZL=0x0080;
constexpr std::uint32_t Caps=static_cast<std::uint32_t>(Feature::Input)|static_cast<std::uint32_t>(Feature::Rumble);
constexpr AxisCalibration Axis{512,2048,3584,0.04};
constexpr TouchCalibration Touch{92,401,3975,3841,0,1,1,0};
constexpr MotionCalibration Motion{{},{1024,1024,1024},{},{4096,4096,4096}};
struct Stats {
    unsigned reports{}, rejected{}, stale_rejected{}, guest_reads{}, inactive_reads{}, neutral_releases{};
    unsigned guest_axes{}, guest_motion{}, guest_touch{}, motor_commands{}, motor_on_reads{};
    std::array<unsigned,2> leg_reads{};
    std::uint32_t guest_pressed{};
};
std::atomic_bool enabled{};
std::mutex mutex;
Session session;
Stats stats;
gp_decoder decoder{};
std::uint64_t generation{}, sequence{};
std::uint32_t token{}, hold{};
unsigned legs{}, motor_bits{};
std::array<std::uint8_t,15> motor{};
std::array<std::uint8_t,GP_WIRE_HEADER+InputReportSize> previous_frame{};
std::size_t previous_size{};
Session::Clock::time_point motor_start{};
bool live{}, kart_scenario{}, remote_input{}, remote_rumble{};

void Decode(std::span<const std::uint8_t> bytes) {
    for (std::size_t offset=0;offset<bytes.size();) {
        const auto n=std::min(bytes.size()-offset,std::size_t{23});
        gp_decode(&decoder,bytes.data()+offset,n,[](void*,const gp_frame* f) {
            if (f->token!=token) { ++stats.stale_rejected; return; }
            if (f->type!=GP_INPUT_REPORT || f->request!=sequence ||
                !session.AcceptInput(generation,{f->payload,f->size},Session::Clock::now())) {
                ++stats.rejected; return;
            }
            ++stats.reports;
        },nullptr);
        offset+=n;
    }
}
}

void Open(bool remote) {
    std::scoped_lock guard(mutex);
    if (enabled || live) throw std::logic_error("Simulated GamePad already open");
    stats={}; decoder={}; hold=0; legs=0; motor_bits=0; previous_size=0;
    remote_input=remote; remote_rumble=false;
    // Only the private harness sets the title-specific driving script.
    char* scenario=nullptr;
    std::size_t size=0;
    if (_dupenv_s(&scenario,&size,"CEMUX_OFFLINE_DRC_SIM_SCENE")==0)
        kart_scenario=scenario && std::string_view(scenario)=="kart";
    std::free(scenario);
    enabled=true;
}
void Close() {
    std::scoped_lock guard(mutex);
    session.RequestDisconnect();
    session.BackendReleased(generation);
    live=false; motor_bits=0; remote_rumble=false; enabled=false;
}
bool Begin(std::uint32_t next_token) {
    std::scoped_lock guard(mutex);
    if (!enabled || live || (!remote_input && legs>=stats.leg_reads.size()) || !next_token || (legs && next_token==token)) return false;
    const auto id=session.Begin();
    if (!id) return false;
    generation=*id;
    if (!session.BackendReady(generation,Caps)) return false;
    token=next_token; ++legs; live=true; decoder={};
    if (previous_size) Decode({previous_frame.data(),previous_size});
    return true;
}
bool Report(std::uint64_t elapsed_us,bool hold_for_disconnect) {
    std::scoped_lock guard(mutex);
    if (!live) return false;
    const auto ms=elapsed_us/1000;
    const auto phase=ms%2000;
    std::uint16_t buttons=phase<200?static_cast<std::uint16_t>(A):0;
    // Do not back out of character selection while the first file is opening.
    if (kart_scenario) {
        if ((legs==2 || ms>=20000) && phase<1750) buttons|=static_cast<std::uint16_t>(A);
        if (legs==2 && ms>=9000 && phase>=1750 && phase<1880) buttons|=static_cast<std::uint16_t>(B);
        if (hold_for_disconnect) buttons=static_cast<std::uint16_t>(A|ZL);
    } else {
        if (legs==2 && ms>=13500 && phase>=900 && phase<1100) buttons|=static_cast<std::uint16_t>(B);
        if (legs==2 && ms>=13500 && phase>=1100 && phase<1500) buttons|=static_cast<std::uint16_t>(ZL|Y);
        if (legs==1 && ms>=20500 && ms<20800) buttons|=static_cast<std::uint16_t>(Plus);
        if (hold_for_disconnect) buttons=static_cast<std::uint16_t>(ZL|Y);
    }
    std::array<std::uint8_t,InputReportSize> raw{};
    const auto seq=static_cast<std::uint32_t>(++sequence);
    gp_put16(raw.data(),static_cast<std::uint16_t>(seq));
    raw[2]=static_cast<std::uint8_t>(buttons>>8); raw[3]=static_cast<std::uint8_t>(buttons);
    const bool moving=hold_for_disconnect || (kart_scenario?(legs==2 && ms>=3500 && phase<1300):
        (ms>=550 && phase>=350 && phase<1500));
    gp_put16(raw.data()+6,moving?(legs==1?3072:1024):2048);
    for (unsigned i=1;i<4;++i) gp_put16(raw.data()+6+2*i,2048);
    gp_put16(raw.data()+15,moving?256:0);
    gp_put16(raw.data()+19,1024);
    if (moving) raw[28]=16; // LE signed 24-bit pitch fixture: 4096 / 4096 rad/s.
    const bool touch=hold_for_disconnect || ((!kart_scenario || legs==2) && ms>=900 && phase>=550 && phase<750);
    if (touch) {
        for (unsigned i=0;i<10;++i) {
            gp_put16(raw.data()+36+4*i,2034); gp_put16(raw.data()+38+4*i,2300);
        }
        raw[37]|=0x50;
    }
    const gp_frame f{GP_INPUT_REPORT,token,seq,raw.data(),static_cast<std::uint16_t>(raw.size())};
    const auto count=stats.reports;
    previous_size=gp_encode(previous_frame.data(),previous_frame.size(),&f);
    Decode({previous_frame.data(),previous_size});
    return stats.reports==count+1;
}
bool RemoteReport(std::span<const std::uint8_t> raw) {
    std::scoped_lock guard(mutex);
    if (!remote_input || !live || !session.AcceptInput(generation,raw,Session::Clock::now())) return false;
    ++sequence; ++stats.reports;
    return true;
}
void Disconnect() {
    std::scoped_lock guard(mutex);
    live=false; motor_bits=0; remote_rumble=false;
    session.RequestDisconnect();
}
bool Release() {
    std::scoped_lock guard(mutex);
    return !live && session.BackendReleased(generation);
}
static std::optional<Sample> ReadSample(bool remote_only) {
    if (!enabled) return std::nullopt;
    std::scoped_lock guard(mutex);
    if (!enabled || (remote_only && !remote_input)) return std::nullopt;
    const auto snapshot=session.Read(Session::Clock::now(),remote_input?std::chrono::milliseconds(120):Session::InputTimeout);
    if (remote_only && !snapshot.input) return std::nullopt;
    Sample out;
    out.generation=snapshot.generation;
    out.sequence=sequence;
    ++stats.guest_reads;
    if (const auto& input=snapshot.input) {
        out.valid=true;
        out.hold=input->buttons & 0xfffcu; // Never inject HOME/SYNC in this private test.
        if (remote_only) out.link_buttons=link_buttons::Read(input->raw.data());
        if (input->extra_buttons&0x80u) out.hold|=0x00040000u;
        if (input->extra_buttons&0x40u) out.hold|=0x00020000u;
        for (unsigned i=0;i<4;++i) out.sticks[i]=static_cast<float>(NormalizeAxis(input->sticks[i],Axis).value_or(0.0));
        if (out.sticks[0]>0.5f) out.hold|=0x20000000u;
        if (out.sticks[0]<-0.5f) out.hold|=0x40000000u;
        if (remote_input) {
            if (out.sticks[1]>0.5f) out.hold|=0x10000000u;
            if (out.sticks[1]<-0.5f) out.hold|=0x08000000u;
            if (out.sticks[2]>0.5f) out.hold|=0x02000000u;
            if (out.sticks[2]<-0.5f) out.hold|=0x04000000u;
            if (out.sticks[3]>0.5f) out.hold|=0x01000000u;
            if (out.sticks[3]<-0.5f) out.hold|=0x00800000u;
        }
        out.touching=input->TouchPressed();
        if (out.touching) if (auto xy=NormalizeTouch(*input,Touch)) {
            out.touch={static_cast<float>((*xy)[0]),static_cast<float>((*xy)[1])};
        }
        if (const auto motion=NormalizeMotion(*input,Motion)) for (unsigned i=0;i<3;++i) {
            out.acceleration[i]=static_cast<float>(motion->acceleration_g[i]);
            out.gyro[i]=static_cast<float>(motion->angular_velocity[i]);
        }
        ++stats.leg_reads[legs==1?0:1];
        stats.guest_axes+=out.sticks[0]!=0;
        stats.guest_motion+=out.acceleration[0]!=0 && out.gyro[2]!=0;
        stats.guest_touch+=out.touching;
    } else if (!live && legs) {
        ++stats.inactive_reads;
        stats.neutral_releases+=hold!=0;
    }
    if (!remote_only) {
        out.pressed=out.hold & ~hold; out.released=hold & ~out.hold; hold=out.hold;
        stats.guest_pressed|=out.pressed;
    }
    return out;
}
std::optional<Sample> Read() { return ReadSample(false); }
std::optional<Sample> ReadRemote() { return ReadSample(true); }
bool RemoteAttached() {
    if (!enabled) return false;
    std::scoped_lock guard(mutex);
    return enabled && remote_input && live;
}
void SetRemoteRumble(bool on) {
    std::scoped_lock guard(mutex);
    remote_rumble=on && enabled && live && remote_input;
}
bool Motor(const std::uint8_t* pattern,unsigned bits) {
    if (!enabled) return false;
    std::scoped_lock guard(mutex);
    if (!enabled) return false;
    if (!live || !pattern || !bits) { motor_bits=0; return true; }
    motor_bits=std::min(bits,120u);
    std::copy_n(pattern,(motor_bits+7)/8,motor.begin());
    motor_start=Session::Clock::now();
    ++stats.motor_commands;
    return true;
}
bool MotorOn() {
    std::scoped_lock guard(mutex);
    if (!live) return false;
    if (remote_rumble) { ++stats.motor_on_reads; return true; }
    if (!motor_bits) return false;
    const auto us=std::chrono::duration_cast<std::chrono::microseconds>(Session::Clock::now()-motor_start).count();
    if (us<0 || us>=1000020) { motor_bits=0; return false; }
    const auto bit=static_cast<unsigned>(us/16667)*2;
    if (bit>=motor_bits) { motor_bits=0; return false; }
    const auto mask=bit+1<motor_bits?3u:1u;
    const bool on=(motor[bit/8]>>(bit%8)&mask)!=0;
    stats.motor_on_reads+=on;
    return on;
}
void Save(std::ostream& out) {
    std::scoped_lock guard(mutex);
    out<<"input_reports="<<stats.reports<<"\ninput_rejected="<<stats.rejected
       <<"\nstale_input_rejected="<<stats.stale_rejected<<"\nguest_reads="<<stats.guest_reads
       <<"\nguest_disconnected_reads="<<stats.inactive_reads<<"\nguest_neutral_releases="<<stats.neutral_releases
       <<"\nguest_axis_reads="<<stats.guest_axes<<"\nguest_motion_reads="<<stats.guest_motion
       <<"\nguest_touch_reads="<<stats.guest_touch<<"\nguest_pressed_mask="<<stats.guest_pressed
       <<"\nguest_first_reads="<<stats.leg_reads[0]<<"\nguest_reconnected_reads="<<stats.leg_reads[1]
       <<"\nguest_motor_commands="<<stats.motor_commands<<"\nrumble_source_on_ticks="<<stats.motor_on_reads<<'\n';
}
}
