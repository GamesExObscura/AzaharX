// SPDX-License-Identifier: GPL-2.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include "AllyLan.h"
#include "LinkAmiibo.h"
#include "LinkNfcDemand.h"
#include "LinkNfcWrite.h"
#include "LinkIr.h"
#include "LinkDimensionsLights.h"
#include "LinkCamera.h"
#include "LinkMic.h"
#include "LinkTiming.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
#include <utility>

namespace gamepad::ally {
namespace {
constexpr std::size_t Header=8, MaxVideo=550*1024, QueueLimit=700*1024;
bool SizeOK(Type t,std::size_t n) {
    switch(t) {
    case Type::Challenge: return n==16;
    case Type::Proof: case Type::Ready: return n==32;
    case Type::Video: return n>9 && n<=MaxVideo;
    case Type::Audio: return n==PcmBytes+1;
    case Type::Input: return n==ReportBytes;
    case Type::Ping: case Type::Pong: return n==8;
    case Type::Microphone: return n==0 || n==link_mic::Bytes;
    case Type::VideoRefresh: return n==0;
    case Type::NfcWant: return n==5;
    case Type::PhysicalAmiibo: return n==536||n==544;
    case Type::PhysicalAmiiboWrite:return n==1072+link_amiibo::MacBytes;
    case Type::PhysicalAmiiboWritten:return n==6+link_amiibo::MacBytes;
    case Type::IrLease: return n==1;
    case Type::IrState: return n==2;
    case Type::IrRequest: return n>=7&&n<=526;
    case Type::IrReply: return n>=8&&n<=528;
    case Type::Amiibo:
#ifdef CEMUX_ALLY_AMIIBO
        return link_amiibo::TagSize(n);
#else
        return false;
#endif
    case Type::AmiiboResult:
#ifdef CEMUX_ALLY_AMIIBO
        return n==1;
#else
        return false;
#endif
    case Type::Figure:
#ifdef CEMUX_ALLY_AMIIBO
        return n==2 || n==182 || n==322 || n==1026;
#else
        return false;
#endif
    case Type::CameraOffer: case Type::CameraWant: return n==1;
    case Type::CameraFrame: return n==1+link_camera::Chunk || n==1+link_camera::Payload(link_camera::Chunks-1);
    case Type::HostMode: return n==1;
    case Type::StreamState: case Type::MicWant: return n==1;
    case Type::BottomScreen: return n>1 && n<=1+BottomBytes;
    case Type::FigureWriteCaps: return n==1;
    case Type::FigureMove: return n==18+link_amiibo::MacBytes;
    case Type::PortalWatch: return n==1;
    case Type::PortalColors: return n==10;
    case Type::WritableFigure: case Type::FigureSaved: {
        const auto overhead=link_amiibo::MacBytes+(t==Type::WritableFigure?link_amiibo::WriteHeader:link_amiibo::SaveHeader);
        if (n<=overhead) return false;
        for (unsigned i=0;i<link_amiibo::FamilyCount;++i)
            if (link_amiibo::FigureSize(static_cast<link_amiibo::Family>(i),n-overhead)) return true;
        return false;
    }
    }
    return false;
}
bool LocalIPv4(std::uint32_t n) {
    n=ntohl(n);
    return (n>=0x7f000001u&&n<=0x7f000003u) || (n>>24)==10 || (n>>20)==0xac1 || (n>>16)==0xc0a8;
}
sockaddr_in Address(const std::string& ip) {
    sockaddr_in a{}; a.sin_family=AF_INET; a.sin_port=htons(Port);
    if (inet_pton(AF_INET,ip.c_str(),&a.sin_addr)!=1 || !LocalIPv4(a.sin_addr.s_addr))
        throw std::runtime_error("Use a private IPv4 address (or 127.0.0.1 for loopback)");
    return a;
}
bool Nonblocking(SOCKET s) { u_long on=1; return ioctlsocket(s,FIONBIO,&on)==0; }
}
std::uint64_t Now() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
std::string Env(const char* name) {
#ifdef __MINGW32__
    const auto* value=std::getenv(name);
    return value?std::string(value):std::string{};
#else
    char* value=nullptr; std::size_t n=0;
    if (_dupenv_s(&value,&n,name) || !value) return {};
    std::string out(value); std::free(value); return out;
#endif
}
Key ParseKey(std::string_view text) {
    if (text.size()==22) {
        constexpr std::string_view alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        Key key{};
        unsigned bits=0, count=0;
        std::size_t offset=0;
        for (char c:text) {
            const auto digit=alphabet.find(c);
            if (digit==alphabet.npos) throw std::runtime_error("The short code is case-sensitive; use the exact code from the host");
            bits=(bits<<6)|static_cast<unsigned>(digit); count+=6;
            if (count>=8) { count-=8; key[offset++]=static_cast<std::uint8_t>(bits>>count); }
        }
        if (bits&15u) throw std::runtime_error("Invalid short connection code");
        return key;
    }
    if (text.size()!=32) throw std::runtime_error("Use the 22-character code from the host or the original 32-character hexadecimal code");
    const auto digit=[](char c) {
        if (c>='0' && c<='9') return c-'0';
        if (c>='a' && c<='f') return c-'a'+10;
        if (c>='A' && c<='F') return c-'A'+10;
        throw std::runtime_error("The connection code must be hexadecimal");
    };
    Key key{};
    for (std::size_t i=0;i<key.size();++i) key[i]=static_cast<std::uint8_t>(digit(text[i*2])*16+digit(text[i*2+1]));
    return key;
}
void Put64(std::uint8_t* p,std::uint64_t v) { for(unsigned i=0;i<8;++i) p[i]=static_cast<std::uint8_t>(v>>(8*i)); }
std::uint64_t Get64(const std::uint8_t* p) {
    std::uint64_t v=0;
    for(unsigned i=0;i<8;++i) v|=std::uint64_t(p[i])<<(8*i);
    return v;
}
static std::array<std::uint8_t,32> Hmac(Key key,std::span<std::uint8_t> message) {
    std::array<std::uint8_t,32> out{};
    BCRYPT_ALG_HANDLE alg{};
    if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,BCRYPT_ALG_HANDLE_HMAC_FLAG)<0)
        throw std::runtime_error("CNG HMAC setup failed");
#ifdef __MINGW32__
    ULONG object_size{}, returned{};
    auto status=BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&object_size),sizeof(object_size),&returned,0);
    Bytes object(object_size);BCRYPT_HASH_HANDLE hash{};
    if(status>=0) status=BCryptCreateHash(alg,&hash,object.data(),object_size,key.data(),static_cast<ULONG>(key.size()),0);
    if(status>=0) status=BCryptHashData(hash,message.data(),static_cast<ULONG>(message.size()),0);
    if(status>=0) status=BCryptFinishHash(hash,out.data(),static_cast<ULONG>(out.size()),0);
    if(hash) BCryptDestroyHash(hash);
#else
    const auto status=BCryptHash(alg,key.data(),static_cast<ULONG>(key.size()),message.data(),
        static_cast<ULONG>(message.size()),out.data(),static_cast<ULONG>(out.size()));
#endif
    BCryptCloseAlgorithmProvider(alg,0);
    if (status<0) throw std::runtime_error("CNG HMAC failed");
    return out;
}
std::array<std::uint8_t,32> Proof(Key key,std::span<const std::uint8_t> nonce,std::uint8_t role) {
    std::array<std::uint8_t,17> message{};
    if (nonce.size()!=16) throw std::logic_error("Invalid LAN challenge");
    std::copy(nonce.begin(),nonce.end(),message.begin()); message.back()=role;
    return Hmac(key,message);
}
Bytes SignedFigure(Key key,const Key& nonce,Type type,std::span<const std::uint8_t> data) {
    Bytes message(nonce.begin(),nonce.end());
    message.push_back(static_cast<std::uint8_t>(type));
    message.insert(message.end(),data.begin(),data.end());
    const auto mac=Hmac(key,message);
    Bytes out(data.begin(),data.end());
    out.insert(out.end(),mac.begin(),mac.end());
    return out;
}
bool VerifyFigure(Key key,const Key& nonce,Type type,std::span<const std::uint8_t> data) {
    if (!SizeOK(type,data.size()) || data.size()<link_amiibo::MacBytes) return false;
    const auto expected=SignedFigure(key,nonce,type,data.first(data.size()-link_amiibo::MacBytes));
    return Same(data.last(link_amiibo::MacBytes),std::span(expected).last(link_amiibo::MacBytes));
}
bool Same(std::span<const std::uint8_t> a,std::span<const std::uint8_t> b) {
    if (a.size()!=b.size()) return false;
    unsigned difference=0;
    for (std::size_t i=0;i<a.size();++i) difference|=a[i]^b[i];
    return difference==0;
}
Sockets::Sockets() { WSADATA data{}; if (WSAStartup(MAKEWORD(2,2),&data)) throw std::runtime_error("Winsock startup failed"); }
Sockets::~Sockets() { WSACleanup(); }
void Peer::Attach(std::uintptr_t s) {
    Close(); socket_=s; send_stalled_=false;
    if (!Nonblocking(s)) { Close(); return; }
    const int yes=1, buffer=64*1024;
    setsockopt(s,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&yes),sizeof(yes));
    setsockopt(s,SOL_SOCKET,SO_SNDBUF,reinterpret_cast<const char*>(&buffer),sizeof(buffer));
}
bool Peer::Connect(const std::string& ip) {
    const auto a=Address(ip);
    const auto s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if (s==INVALID_SOCKET) return false;
    Attach(s);
    if (!Open()) return false;
    if (connect(s,reinterpret_cast<const sockaddr*>(&a),sizeof(a))==0) return true;
    if (WSAGetLastError()==WSAEWOULDBLOCK) {
        fd_set write{},error{}; FD_SET(s,&write); FD_SET(s,&error); timeval timeout{0,250000};
        if (select(0,nullptr,&write,&error,&timeout)>0 && FD_ISSET(s,&write)) return true;
    }
    Close(); return false;
}
bool Peer::SameComputer() const noexcept {
    if(!Open())return false;
    sockaddr_in local{},remote{};int localSize=sizeof(local),remoteSize=sizeof(remote);
    return getsockname(SOCKET(socket_),reinterpret_cast<sockaddr*>(&local),&localSize)==0&&
        getpeername(SOCKET(socket_),reinterpret_cast<sockaddr*>(&remote),&remoteSize)==0&&
        local.sin_family==AF_INET&&remote.sin_family==AF_INET&&local.sin_addr.s_addr==remote.sin_addr.s_addr;
}
void Peer::Close() noexcept {
    if (Open()) closesocket(std::exchange(socket_,Invalid));
    output_.clear(); input_.clear(); pending_=sent_=0; send_progress_=0;
}
bool Peer::Queue(Type type,std::span<const std::uint8_t> data) {
    if (!Open() || !SizeOK(type,data.size()) || data.size()+Header>QueueLimit-pending_ || output_.size()>=64) return false;
    Bytes bytes(Header+data.size());
    bytes[0]='G'; bytes[1]='P'; bytes[2]='A'; bytes[3]=static_cast<std::uint8_t>(type);
    for(unsigned i=0;i<4;++i) bytes[4+i]=static_cast<std::uint8_t>(data.size()>>(8*i));
    std::copy(data.begin(),data.end(),bytes.begin()+Header);
    const auto now=Now();
    if (output_.empty()) send_progress_=now;
    pending_+=bytes.size(); output_.push_back({std::move(bytes),now}); return true;
}
bool Peer::QueueMedia(Type type,std::span<const std::uint8_t> data) {
    const auto age=output_.empty()?0:Now()-output_.front().at;
    return MediaQueueRoom(pending_,output_.size(),age) && Queue(type,data);
}
bool Peer::QueueCamera(std::span<const std::uint8_t> data) {
    return pending_<4096 && Queue(Type::CameraFrame,data);
}
bool Peer::Poll(const Handler& handler,unsigned message_budget) {
    if (!Open() || !Flush()) return false;
    const auto drain=[&] {
        std::size_t pos=0;
        while (message_budget && input_.size()-pos>=Header) {
            const auto* p=input_.data()+pos;
            const auto type=static_cast<Type>(p[3]);
            std::size_t size=0;
            for(unsigned j=0;j<4;++j) size|=std::size_t(p[4+j])<<(8*j);
            if (p[0]!='G' || p[1]!='P' || p[2]!='A' || !SizeOK(type,size)) { Close(); return false; }
            if (input_.size()-pos<Header+size) break;
            if (!handler(type,{p+Header,size})) { Close(); return false; }
            pos+=Header+size; --message_budget;
        }
        if (pos) input_.erase(input_.begin(),input_.begin()+static_cast<std::ptrdiff_t>(pos));
        return true;
    };
    if (!drain()) return false;
    std::array<std::uint8_t,16384> bytes;
    for (unsigned i=0;i<8 && message_budget;++i) {
        const int n=recv(socket_,reinterpret_cast<char*>(bytes.data()),static_cast<int>(bytes.size()),0);
        if (!n || (n<0 && WSAGetLastError()!=WSAEWOULDBLOCK)) { Close(); return false; }
        if (n<0) break;
        input_.insert(input_.end(),bytes.begin(),bytes.begin()+n);
        if (!drain()) return false;
    }
    return Flush();
}
bool Peer::Flush() {
    for (unsigned i=0;i<16 && !output_.empty();++i) {
        const auto& front=output_.front();
        if (WriteStalled(Now(),send_progress_)) { send_stalled_=true; Close(); return false; }
        const auto n=send(socket_,reinterpret_cast<const char*>(front.bytes.data()+sent_),
            static_cast<int>(front.bytes.size()-sent_),0);
        if (n<0 && WSAGetLastError()==WSAEWOULDBLOCK) break;
        if (n<=0) { Close(); return false; }
        send_progress_=Now();
        sent_+=static_cast<std::size_t>(n);
        if (sent_==front.bytes.size()) { pending_-=sent_; output_.pop_front(); sent_=0; }
    }
    return true;
}
Host::Host(const std::string& ip,Key key,std::uint8_t writable_families,std::uint8_t features):key_(key),writable_families_(writable_families),features_(features),
#ifdef CEMUX_ALLY_CAMERA
    camera_test_(ip=="127.0.0.1" && Env("CEMUX_ALLY_CAMERA_CHECK")=="1"),
#endif
    test_recovery_(ip=="127.0.0.1" && Env("CEMUX_ALLY_LINK_CHECK")=="1") {
    const auto a=Address(ip);
    const auto s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if (s==INVALID_SOCKET) throw std::runtime_error("Could not create LAN socket");
    const int yes=1;
    if (setsockopt(s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&yes),sizeof(yes)) ||
        bind(s,reinterpret_cast<const sockaddr*>(&a),sizeof(a)) || listen(s,2) || !Nonblocking(s)) {
        const auto error=WSAGetLastError();
        closesocket(s);
        throw std::runtime_error("Could not start Double Shot on "+ip+":"+std::to_string(Port)+" (Winsock "+std::to_string(error)+")");
    }
    listen_=s;
}
Host::~Host() { Drop(); closesocket(listen_); }
void Host::Drop() {
    nfc_demand_supported_=false;nfc_demand_due_=0;
    nfc_write_supported_=false;link_nfc_write::HostMailbox.Disconnect();
    ir_supported_=false;ir_lease_due_=0;link_ir::HostMailbox.Disconnect();
    capture_demand_supported_=false;microphone_wanted_=-1;
    microphone_demand_due_=camera_demand_due_=0;
    peer_.Close(); authenticated_=false; input_.clear(); test_pong_due_=0; refresh_video_=false;
    write_caps_sent_=false; last_mount_id_=0; last_move_id_=0;
    portal_watch_=false; portal_colors_due_=0; portal_colors_={};
#ifdef CEMUX_ALLY_CAMERA
    camera_offered_=camera_wanted_=false; link_camera::HostInbox.Clear();
#endif
#ifdef CEMUX_ALLY_AMIIBO
    link_amiibo::HostInbox.Clear();
#endif
}
void Host::Poll(bool allow_accept) {
    if (!peer_.Open() && allow_accept) {
        sockaddr_in from{}; int size=sizeof(from);
        const auto s=accept(listen_,reinterpret_cast<sockaddr*>(&from),&size);
        if (s!=INVALID_SOCKET) {
            if (!LocalIPv4(from.sin_addr.s_addr)) { closesocket(s); return; }
            peer_.Attach(s); opened_=Now(); last_input_=0; authenticated_=false; input_.clear();
            if (BCryptGenRandom(nullptr,nonce_.data(),static_cast<ULONG>(nonce_.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0 ||
                !peer_.Queue(Type::Challenge,nonce_)) Drop();
        }
    }
    if (!peer_.Open()) return;
    if (!peer_.Poll([&](Type type,std::span<const std::uint8_t> data) {
        if (!authenticated_) {
            if (type!=Type::Proof || !Same(data,Proof(key_,nonce_,1))) { ++denied_; return false; }
            if (!peer_.Queue(Type::Ready,Proof(key_,nonce_,2))) return false;
            ++connections_; authenticated_=true; last_input_=Now(); return true;
        }
        if (type==Type::Ping) {
            if (test_recovery_ && !test_pongs_ && video_attempts_>30) {
                std::copy(data.begin(),data.end(),test_pong_.begin());
                test_pong_due_=Now()+350000; ++test_pongs_;
                return true;
            }
            return peer_.Queue(Type::Pong,data);
        }
        if (type==Type::Microphone) {
            if (data.empty()) link_mic::HostBuffer.Clear();
            else {
#ifdef CEMUX_ALLY_CLEAN_MIC
                ++mic_packets_;
                for (std::size_t i=0;i<data.size();i+=2) {
                    const auto word=static_cast<std::uint16_t>(data[i]|(unsigned{data[i+1]}<<8));
                    mic_peak_=std::max(mic_peak_,static_cast<unsigned>(std::abs(int(std::bit_cast<std::int16_t>(word)))));
                }
#endif
                link_mic::HostBuffer.Push(data);
            }
            return true;
        }
        if (type==Type::VideoRefresh) { refresh_video_=true; ++refresh_requests_; return true; }
        if(type==Type::IrState){
            if(data[0]>1||(data[1]&~0x13u)||(!ir_supported_&&data[0]))return false;
            link_ir::HostMailbox.StatusReport(ir_supported_&&data[0],data[1]&3,(data[1]&0x10)!=0,Now());return true;
        }
        if(type==Type::IrReply){
            if(!ir_supported_)return false;
            const auto id=std::uint32_t(data[0])|(std::uint32_t(data[1])<<8)|(std::uint32_t(data[2])<<16)|(std::uint32_t(data[3])<<24);
            const auto error=unsigned(data[4])|(unsigned(data[5])<<8),n=unsigned(data[6])|(unsigned(data[7])<<8);
            if(!id||n+8!=data.size()||n>520)return false;
            link_ir::HostMailbox.Complete(id,error,data.subspan(8));return true;
        }
#ifdef CEMUX_ALLY_CAMERA
        if (type==Type::CameraOffer) {
            if (data[0]>1) return false;
            camera_offered_=data[0]!=0;
            if (!camera_offered_) { camera_wanted_=false; link_camera::HostInbox.Clear(); }
            return true;
        }
        if (type==Type::CameraFrame) {
            if (!camera_wanted_ || (!camera_test_ && !link_camera::GuestReaders)) return true;
            const auto now=Now();
            if (!link_camera::HostInbox.Push(data,now)) return false;
            if (camera_test_ && data[0]+1u==link_camera::Chunks) {
                using namespace capture;
                std::vector<std::uint8_t> out(GuestSurfaceBytes);
                if (link_camera::HostInbox.Read(out,now) && out[0]==96 && out[CameraWidth]==16 &&
                    out[CameraPitch*CameraHeight]==96 && out.back()==128) ++link_camera::GuestCopies;
            }
            return true;
        }
#endif
#ifdef CEMUX_ALLY_AMIIBO
        if (type==Type::PortalWatch) {
            if (!write_caps_sent_ || !(features_&link_amiibo::DimensionsPortal) || data[0]>1) return false;
            portal_watch_=data[0]!=0; portal_colors_due_=0; return true;
        }
        if (type==Type::FigureMove) {
            using namespace link_amiibo;
            if (!write_caps_sent_ || !(features_&DimensionsPortal) ||
                !(writable_families_&Mask(Family::Dimensions)) || !VerifyFigure(key_,nonce_,type,data)) return false;
            const auto sequence=Get64(data.data()), id=Get64(data.data()+8);
            if (!sequence || sequence<=last_move_id_) return false;
            last_move_id_=sequence;
            if (HostInbox.BeginMove(data[16],data[17],id)) return true;
            const auto busy=static_cast<std::uint8_t>(Result::Busy);
            return peer_.Queue(Type::AmiiboResult,{&busy,1});
        }
        if (type==Type::WritableFigure) {
            using namespace link_amiibo;
            if (!write_caps_sent_ || !VerifyFigure(key_,nonce_,type,data)) return false;
            const auto id=Get64(data.data());
            const auto family=static_cast<Family>(data[8]);
            const unsigned slot=data[9];
            const auto tag=data.subspan(WriteHeader,data.size()-WriteHeader-MacBytes);
            if (id<=last_mount_id_ || data[8]>=FamilyCount || !(writable_families_&Mask(family)) ||
                slot>=Slots(family) || !FigureSize(family,tag.size())) return false;
            last_mount_id_=id;
            if (HostInbox.Begin(family,slot,tag,id)) return true;
            const auto busy=static_cast<std::uint8_t>(Result::Busy);
            return peer_.Queue(Type::AmiiboResult,{&busy,1});
        }
        if(type==Type::PhysicalAmiibo){
            using namespace link_amiibo;
            const auto generation=std::uint32_t(data[0])|(std::uint32_t(data[1])<<8)|(std::uint32_t(data[2])<<16)|(std::uint32_t(data[3])<<24);
            if(!nfc_demand_supported_)return false;
            const bool current=link_nfc::HostDemand.Matches(generation);
            if(current&&HostInbox.Begin(Family::Amiibo,0,data.subspan(4),0,generation)){
                // Physical placements carry no digital file write identity.
                // The emulator arms a separate physical callback at placement.
                return true;
            }
            const auto result=std::uint8_t(current?Result::Busy:Result::NotReady);
            return peer_.Queue(Type::AmiiboResult,{&result,1});
        }
        if(type==Type::PhysicalAmiiboWritten){
            if(!nfc_write_supported_||!VerifyFigure(key_,nonce_,type,data))return false;
            const auto id=std::uint32_t(data[0])|(std::uint32_t(data[1])<<8)|(std::uint32_t(data[2])<<16)|(std::uint32_t(data[3])<<24);
            link_nfc_write::HostMailbox.Complete(id,unsigned(data[4])|(unsigned(data[5])<<8));return true;
        }
        if (type==Type::Amiibo || type==Type::Figure) {
            using namespace link_amiibo;
            const auto family=type==Type::Amiibo?Family::Amiibo:static_cast<Family>(data[0]);
            const unsigned slot=type==Type::Amiibo?0u:data[1];
            const auto tag=type==Type::Amiibo?data:data.subspan(2);
            const bool valid=type==Type::Amiibo || ValidFigure(family,slot,tag.size());
            if (valid && HostInbox.Begin(family,slot,tag)) return true;
            const auto result=static_cast<std::uint8_t>(valid?Result::Busy:Result::Invalid);
            return peer_.Queue(Type::AmiiboResult,{&result,1});
        }
#endif
        if (type!=Type::Input) return false;
#ifdef CEMUX_ALLY_AMIIBO
        if (writable_families_ && !write_caps_sent_ &&
            std::ranges::equal(link_amiibo::WriteMarker,data.subspan(link_amiibo::WriteMarkerOffset,4))) {
            const std::uint8_t caps=writable_families_|gamepad::link_amiibo::Skylanders16|features_;
            if (!peer_.Queue(Type::FigureWriteCaps,{&caps,1})) return false;
            write_caps_sent_=true;
        }
#endif
        const auto now=Now();
        if (last_input_) {
            const auto gap=now-last_input_;
            peak_input_gap_=std::max(peak_input_gap_,gap);
#ifdef CEMUX_ALLY_DOUBLE_SHOT_TUNED
            input_gaps_30_+=gap>30000;
            input_gaps_120_+=gap>=120000;
#endif
        }
        // Opt-in bit: accepted handheld receivers never request new messages.
        nfc_demand_supported_=data[116]=='D'&&data[117]=='S'&&data[118]==1&&(data[119]&8);
        nfc_write_supported_=data[116]=='D'&&data[117]=='S'&&data[118]==1&&(data[119]&32);
        link_nfc_write::HostMailbox.Available(nfc_write_supported_,now);
        const bool ir=data[116]=='D'&&data[117]=='S'&&data[118]==1&&(data[119]&16);
        if(!ir&&ir_supported_)link_ir::HostMailbox.Disconnect();
        ir_supported_=ir;
        capture_demand_supported_=data[116]=='D'&&data[117]=='S'&&data[118]==1&&(data[119]&4);
        if(capture_demand_supported_)link_mic::PhysicalMode=true;
        input_.assign(data.begin(),data.end()); last_input_=now; return true;
    })) { if (authenticated_) { if (peer_.SendStalled()) ++send_stalls_; else ++peer_closes_; } Drop(); return; }
    const auto now=Now();
    if(authenticated_&&ir_supported_){
        // This is also the host opt-in reply. A new receiver never sends IR
        // messages to older hosts which do not recognize the capability bit.
        if(now>=ir_lease_due_){const std::uint8_t lease=link_ir::HostMailbox.Lease(now);
            if(!peer_.Queue(Type::IrLease,{&lease,1})){Drop();return;}ir_lease_due_=now+200'000;}
        link_ir::Request request;
        if(link_ir::HostMailbox.TakeRequest(request,now)){
            Bytes body(6+request.bytes);for(unsigned i=0;i<4;++i)body[i]=std::uint8_t(request.id>>(8*i));body[4]=std::uint8_t(request.bytes);body[5]=std::uint8_t(request.bytes>>8);
            std::copy_n(request.data.begin(),request.bytes,body.begin()+6);
            if(!peer_.Queue(Type::IrRequest,body)){Drop();return;}
        }
    }
#ifdef CEMUX_ALLY_CAMERA
    if(authenticated_&&capture_demand_supported_){
        const bool want=link_mic::HostBuffer.Requested();
        if(microphone_wanted_!=int(want)||now>=microphone_demand_due_){
            const std::uint8_t value=want;
            if(!peer_.Queue(Type::MicWant,{&value,1})){Drop();return;}
            microphone_wanted_=int(want);microphone_demand_due_=now+200'000;
        }
    }
    if (authenticated_ && camera_offered_) {
        const bool want=camera_test_ || link_camera::GuestReaders.load()>0;
        if (want!=camera_wanted_||(capture_demand_supported_&&now>=camera_demand_due_)) {
            const std::uint8_t value=want;
            if (!peer_.Queue(Type::CameraWant,{&value,1})) { Drop(); return; }
            camera_wanted_=want;camera_demand_due_=now+200'000;
            if (!want) link_camera::HostInbox.Clear();
        }
    }
#endif
#ifdef CEMUX_ALLY_AMIIBO
    if(authenticated_&&nfc_demand_supported_&&now>=nfc_demand_due_){
        const auto demand=link_nfc::HostDemand.Snapshot();
        std::array<std::uint8_t,5> message{std::uint8_t(demand.wanted)};
        for(unsigned i=0;i<4;++i)message[i+1]=std::uint8_t(demand.generation>>(8*i));
        if(!peer_.Queue(Type::NfcWant,message)){Drop();return;}
        nfc_demand_due_=now+200000;
    }
    if(authenticated_&&nfc_write_supported_){
        link_nfc_write::Request request;
        if(link_nfc_write::HostMailbox.TakeRequest(request,now)){
            Bytes body(1072);for(unsigned i=0;i<4;++i){body[i]=std::uint8_t(request.id>>(i*8));body[4+i]=std::uint8_t(request.generation>>(i*8));}
            std::copy(request.before.begin(),request.before.end(),body.begin()+8);
            std::copy(request.after.begin(),request.after.end(),body.begin()+540);
            if(!peer_.Queue(Type::PhysicalAmiiboWrite,SignedFigure(key_,nonce_,Type::PhysicalAmiiboWrite,body))){Drop();return;}
        }
    }
    if (authenticated_) {
        if (portal_watch_ && now>=portal_colors_due_) {
            const auto colors=link_amiibo::PortalLights.Snapshot(now/1000);
            if (!portal_colors_due_ || colors!=portal_colors_) {
                if (!peer_.Queue(Type::PortalColors,colors)) { Drop(); return; }
                portal_colors_=colors;
            }
            portal_colors_due_=now+50000;
        }
        const auto send=[&](const link_amiibo::SavedFigure& saved) {
            Bytes message(link_amiibo::SaveHeader);
            Put64(message.data(),saved.id);
            Put64(message.data()+8,saved.revision);
            message.insert(message.end(),saved.bytes.begin(),saved.bytes.end());
            return peer_.Queue(Type::FigureSaved,SignedFigure(key_,nonce_,Type::FigureSaved,message));
        };
        const auto outbound=link_amiibo::HostInbox.Drain();
        for (const auto& update:outbound.before) if (!send(update)) { Drop(); return; }
        if (outbound.reply) {
            const auto value=static_cast<std::uint8_t>(*outbound.reply);
            if (!peer_.Queue(Type::AmiiboResult,{&value,1})) { Drop(); return; }
        }
        if (outbound.after && !send(*outbound.after)) { Drop(); return; }
    }
#endif
    if (test_pong_due_ && now>=test_pong_due_) {
        test_pong_due_=0;
        if (!peer_.Queue(Type::Pong,test_pong_)) { Drop(); return; }
    }
    if (!authenticated_ && now-opened_>1500000) Drop();
    else if (authenticated_ && now-last_input_>1000000) { ++input_timeouts_; Drop(); }
}
bool Host::Publish(Type t,std::span<const std::uint8_t> data) {
    if (!Ready()) return false;
    if (t==Type::Video || t==Type::Audio || t==Type::BottomScreen) {
        if (t==Type::Video && std::exchange(refresh_video_,false)) return false;
        if (t==Type::Video && test_recovery_ && ++video_attempts_==90) { ++test_frames_; return false; }
        if (peer_.QueueMedia(t,data)) return true;
        if (t==Type::Audio) ++dropped_audio_; else ++dropped_video_;
        return false;
    }
    if (peer_.Queue(t,data)) return true;
    Drop(); return false;
}
Bytes Host::TakeInput() { return std::exchange(input_,{}); }
}
