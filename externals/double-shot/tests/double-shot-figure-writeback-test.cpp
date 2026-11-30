// SPDX-License-Identifier: GPL-2.0-only
#include "AllyLan.h"
#define NOMINMAX
#include "LinkFigureFile.h"
#include "LinkDimensionsLights.h"
#include <iostream>
#include <stdexcept>
#include <thread>

namespace a=gamepad::ally;
namespace n=gamepad::link_amiibo;
namespace fs=std::filesystem;

static void Check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
static a::Bytes Read(const fs::path& file) {
    std::ifstream stream(file,std::ios::binary);
    return {std::istreambuf_iterator<char>(stream),{}};
}
static void Write(const fs::path& file,const a::Bytes& bytes) {
    std::ofstream stream(file,std::ios::binary|std::ios::trunc);
    Check(bool(stream.write(reinterpret_cast<const char*>(bytes.data()),bytes.size())),"fixture write");
}

struct Harness {
    a::Key key=a::ParseKey("ed207f898de7555c62a80f2dbeeed94a");
    a::Host host{"127.0.0.1",key,15,n::DimensionsPortal};
    a::Peer peer;
    a::Key nonce{};
    bool ready{};
    std::uint8_t caps{},reply{};
    std::uint64_t heartbeat{};
    a::Bytes update;
    a::Bytes colors;

    void Connect() {
        Check(peer.Connect("127.0.0.1"),"connection");
        ready=false; caps=reply=0; update.clear();
        Pump([&]{return ready;});
        std::array<std::uint8_t,a::ReportBytes> input{};
        std::copy(n::WriteMarker.begin(),n::WriteMarker.end(),input.begin()+n::WriteMarkerOffset);
        Check(peer.Queue(a::Type::Input,input),"input packet");
        Pump([&]{return caps==(15|n::Skylanders16|n::DimensionsPortal);});
    }
    void Disconnect() {
        peer.Close();
        host.Poll(false);
        Check(!host.Ready(),"disconnect");
    }
    template<class Done> void Pump(Done done) {
        for (unsigned i=0;i<400 && !done();++i) {
            if (ready && a::Now()-heartbeat>50000) {
                std::array<std::uint8_t,a::ReportBytes> input{};
                std::copy(n::WriteMarker.begin(),n::WriteMarker.end(),input.begin()+n::WriteMarkerOffset);
                Check(peer.Queue(a::Type::Input,input),"heartbeat");
                heartbeat=a::Now();
            }
            host.Poll(true);
            Check(peer.Poll([&](a::Type type,std::span<const std::uint8_t> bytes) {
                switch (type) {
                case a::Type::Challenge:
                    std::ranges::copy(bytes,nonce.begin());
                    return peer.Queue(a::Type::Proof,a::Proof(key,nonce,1));
                case a::Type::Ready:
                    return ready=a::Same(bytes,a::Proof(key,nonce,2));
                case a::Type::FigureWriteCaps: caps=bytes[0]; return true;
                case a::Type::PortalColors: colors.assign(bytes.begin(),bytes.end()); return true;
                case a::Type::AmiiboResult: reply=bytes[0]; return true;
                case a::Type::FigureSaved:
                    if (!a::VerifyFigure(key,nonce,type,bytes)) return false;
                    update.assign(bytes.begin(),bytes.end());
                    return true;
                default: return false;
                }
            }),"peer closed unexpectedly");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        Check(done(),"timeout");
    }
    n::Inbox::Request Mount(n::Family family,unsigned slot,std::uint64_t id,const a::Bytes& tag) {
        a::Bytes scan(n::WriteHeader);
        a::Put64(scan.data(),id); scan[8]=static_cast<std::uint8_t>(family); scan[9]=static_cast<std::uint8_t>(slot);
        scan.insert(scan.end(),tag.begin(),tag.end());
        Check(peer.Queue(a::Type::WritableFigure,a::SignedFigure(key,nonce,a::Type::WritableFigure,scan)),"mount packet");
        std::optional<n::Inbox::Request> request;
        Pump([&]{ if (!request) request=n::HostInbox.Take(); return request.has_value(); });
        Check(request->id==id && request->family==family && request->slot==slot && request->tag==tag,"mount mismatch");
        Check(n::HostInbox.Arm(*request),"arm");
        n::HostInbox.Finish(request->ticket,n::Result::Scanned);
        reply=0;
        Pump([&]{return reply==1;});
        return *request;
    }
};

int wmain(int argc,wchar_t** argv) try {
    Check(argc==2,"specify a new output directory");
    Check(n::VerifyDimensionsLights(),"LEGO light command model");
    const fs::path root(argv[1]);
    Check(fs::create_directory(root),"output must not already exist");
    Harness link;
    constexpr std::array<unsigned,6> sizes{532,540,572,1024,320,180};
    for (unsigned i=0;i<sizes.size();++i) {
        const auto family=static_cast<n::Family>(i<3?0:i-2);
        const unsigned slot=i>=4?3:0;
        a::Bytes initial(sizes[i],4), changed=initial, wrong=initial, edited=initial;
        changed[64]=0xed; wrong[0]=7; edited[65]=0x11;
        const auto path=root/(std::to_string(i)+".bin");
        Write(path,initial);
        link.Connect();
        const auto mount=link.Mount(family,slot,1,initial);
        Check(!n::HostInbox.Commit(mount.ticket,family,slot,wrong),"UID mutation accepted");
        Check(n::HostInbox.Commit(mount.ticket,family,slot,changed),"commit");
        link.Pump([&]{return !link.update.empty();});
        Check(a::Get64(link.update.data())==1 && a::Get64(link.update.data()+8)==1,"revision");
        auto tampered=link.update; tampered[n::SaveHeader+64]^=1;
        Check(!a::VerifyFigure(link.key,link.nonce,a::Type::FigureSaved,tampered),"accepted tampered update");
        const auto body=std::span(link.update).subspan(n::SaveHeader,initial.size());
        Check(n::SaveFigureFile(path,family,initial,body)==n::SaveStatus::Saved,"persist");
        Check(Read(path)==changed,"disk differs");
        const auto signed_update=link.update;
        link.Disconnect();
        Check(!n::HostInbox.Commit(mount.ticket,family,slot,edited),"disconnected ticket still writable");
        link.Connect();
        Check(!a::VerifyFigure(link.key,link.nonce,a::Type::FigureSaved,signed_update),"old session packet accepted");
        link.Mount(family,slot,1,Read(path));
        Write(path,edited);
        Check(n::SaveFigureFile(path,family,changed,initial)==n::SaveStatus::Conflict && Read(path)==edited,
              "external edit overwritten");
        link.Disconnect();
        std::cout << "PASS family="<<unsigned(family)<<" bytes="<<sizes[i]<<" persist, reconnect, tamper, conflict\n";
    }
    unsigned backups{};
    for (const auto& item:fs::directory_iterator(root)) if (item.path().extension()==L".bak") {
        const auto bytes=Read(item.path());
        Check(std::ranges::all_of(bytes,[](auto byte){return byte==4;}),"backup did not preserve original bytes");
        ++backups;
    }
    Check(backups==sizes.size(),"missing backup");
    link.Connect();
    std::array<n::Inbox::Request,16> mounts{};
    std::array<a::Bytes,16> tags{};
    for (unsigned slot=0;slot<16;++slot) {
        tags[slot].assign(1024,static_cast<std::uint8_t>(slot+1));
        mounts[slot]=link.Mount(n::Family::Skylanders,slot,slot+1,tags[slot]);
        Write(root/("sky-"+std::to_string(slot)+".bin"),tags[slot]);
    }
    Check(!n::HostInbox.Commit(mounts[15].ticket,n::Family::Skylanders,16,tags[15]),"out of bounds write");
    for (unsigned slot=0;slot<16;++slot) {
        auto changed=tags[slot]; changed[64]^=0x80;
        link.update.clear();
        Check(n::HostInbox.Commit(mounts[slot].ticket,n::Family::Skylanders,slot,changed),"independent slot commit");
        link.Pump([&]{return !link.update.empty();});
        Check(a::Get64(link.update.data())==slot+1,"wrong figure updated");
        const auto path=root/("sky-"+std::to_string(slot)+".bin");
        Check(n::SaveFigureFile(path,n::Family::Skylanders,tags[slot],
              std::span(link.update).subspan(n::SaveHeader,1024))==n::SaveStatus::Saved,"slot save");
        Check(Read(path)==changed,"slot file mismatch");
        tags[slot]=changed;
    }
    // Failed replacement must preserve the previous slot's writer.
    Check(n::HostInbox.Begin(n::Family::Skylanders,15,tags[0],17),"replacement request");
    const auto failed=n::HostInbox.Take();
    Check(failed && n::HostInbox.Arm(*failed),"replacement arm");
    Check(!n::HostInbox.Commit(failed->ticket,n::Family::Skylanders,14,tags[0]),"cross-slot staged commit");
    n::HostInbox.Finish(failed->ticket,n::Result::Busy);
    n::HostInbox.Drain();
    Check(n::HostInbox.Commit(mounts[15].ticket,n::Family::Skylanders,15,tags[15]),"old writer lost on failure");
    Check(n::HostInbox.Begin(n::Family::Skylanders,1,{}),"remove half");
    const auto removed=n::HostInbox.Take();
    n::HostInbox.Finish(removed->ticket,n::Result::Removed); n::HostInbox.Drain();
    Check(!n::HostInbox.Commit(mounts[1].ticket,n::Family::Skylanders,1,tags[1]),"removed writer survived");
    Check(n::HostInbox.Commit(mounts[0].ticket,n::Family::Skylanders,0,tags[0]) &&
          n::HostInbox.Commit(mounts[2].ticket,n::Family::Skylanders,2,tags[2]),"other half/vehicle lost");
    link.Disconnect(); link.Connect();
    for (unsigned slot=0;slot<16;++slot) {
        Check(!n::HostInbox.Commit(mounts[slot].ticket,n::Family::Skylanders,slot,tags[slot]),"stale multi-slot writer");
        link.Mount(n::Family::Skylanders,slot,slot+1,Read(root/("sky-"+std::to_string(slot)+".bin")));
    }
    link.Disconnect();
    std::cout<<"PASS 16 independent Skylanders: signed transport, per-file saves, failed replacement, single-slot removal, reconnect\n";
    link.Connect();
    for (unsigned i=0;i<9;++i) {
        a::Bytes tag(320,static_cast<std::uint8_t>(i+1));
        const auto mounted=link.Mount(n::Family::Infinity,i,i+1,tag);
        const auto path=root/("infinity-"+std::to_string(i)+".bin");
        Write(path,tag);
        auto changed=tag; changed[64]^=0x40; link.update.clear();
        Check(n::HostInbox.Commit(mounted.ticket,n::Family::Infinity,i,changed),"Infinity independent write");
        link.Pump([&]{return !link.update.empty();});
        Check(a::Get64(link.update.data())==i+1 &&
              n::SaveFigureFile(path,n::Family::Infinity,tag,std::span(link.update).subspan(n::SaveHeader,320))==n::SaveStatus::Saved &&
              Read(path)==changed,"Infinity independent disk target");
    }
    Check(n::HostInbox.Begin(n::Family::Infinity,4,{}),"Infinity remove selected disc");
    const auto infinityRemoved=n::HostInbox.Take();
    n::HostInbox.Finish(infinityRemoved->ticket,n::Result::Removed); n::HostInbox.Drain();
    link.Disconnect();
    std::cout<<"PASS Infinity nine independent character/disc files: signed writes, original file targets, selected removal\n";
    link.Connect();
    a::Bytes lego(180,4), second=lego;
    second[1]=9;
    const auto original=link.Mount(n::Family::Dimensions,0,1,lego);
    link.Mount(n::Family::Dimensions,2,2,second);
    Check(!n::HostInbox.BeginMove(0,2,1) && !n::HostInbox.BeginMove(0,7,1) &&
          !n::HostInbox.BeginMove(0,0,1) && !n::HostInbox.BeginMove(0,1,9),"unsafe LEGO move accepted");
    const auto path=root/"lego-moved.bin";
    Write(path,lego);
    lego[64]=19;
    Check(n::HostInbox.Commit(original.ticket,n::Family::Dimensions,0,lego),"LEGO pre-move write");
    link.update.clear(); link.Pump([&]{return !link.update.empty();});
    auto body=std::span(link.update).subspan(n::SaveHeader,180);
    Check(n::SaveFigureFile(path,n::Family::Dimensions,Read(path),body)==n::SaveStatus::Saved,"LEGO pre-move save");
    a::Bytes move(18);
    a::Put64(move.data(),1); a::Put64(move.data()+8,1); move[16]=0; move[17]=1;
    const auto signedMove=a::SignedFigure(link.key,link.nonce,a::Type::FigureMove,move);
    auto bad=signedMove; bad[17]=6;
    Check(!a::VerifyFigure(link.key,link.nonce,a::Type::FigureMove,bad),"LEGO move tamper");
    Check(link.peer.Queue(a::Type::FigureMove,signedMove),"LEGO move queue");
    std::optional<n::Inbox::Request> moving;
    link.Pump([&]{if (!moving) moving=n::HostInbox.Take(); return moving.has_value();});
    Check(moving->move_from==0 && moving->slot==1 && moving->id==1,"LEGO move request");
    lego[65]=23;
    Check(n::HostInbox.Commit(original.ticket,n::Family::Dimensions,0,lego),"LEGO in-flight write");
    n::HostInbox.Finish(moving->ticket,n::Result::Scanned);
    link.reply=0; link.Pump([&]{return link.reply==1;});
    // Reusing the old slot must not capture the moved tag's original callback.
    auto replacement=second; replacement[2]=8;
    link.Mount(n::Family::Dimensions,0,3,replacement);
    lego[66]=31; link.update.clear();
    Check(n::HostInbox.Commit(original.ticket,n::Family::Dimensions,0,lego),"LEGO moved writer lost");
    link.Pump([&]{return !link.update.empty();});
    Check(a::Get64(link.update.data())==1 && a::Get64(link.update.data()+8)==3,"LEGO moved identity/revision changed");
    body=std::span(link.update).subspan(n::SaveHeader,180);
    Check(n::SaveFigureFile(path,n::Family::Dimensions,Read(path),body)==n::SaveStatus::Saved && Read(path)==lego,
          "LEGO moved data not persisted");
    Check(n::HostInbox.BeginMove(1,6,1),"LEGO second move");
    const auto failedMove=n::HostInbox.Take();
    n::HostInbox.Finish(failedMove->ticket,n::Result::Busy); n::HostInbox.Drain();
    Check(n::HostInbox.Commit(original.ticket,n::Family::Dimensions,0,lego),"LEGO failed move detached writer");
    link.Mount(n::Family::Dimensions,1,4,replacement);
    Check(!n::HostInbox.Commit(original.ticket,n::Family::Dimensions,0,lego),"LEGO removed/replaced writer survived");
    link.Disconnect(); link.Connect();
    Check(!a::VerifyFigure(link.key,link.nonce,a::Type::FigureMove,signedMove),"old LEGO move session accepted");
    link.Mount(n::Family::Dimensions,1,1,Read(path));
    link.Disconnect();
    std::cout<<"PASS LEGO signed moves: occupied/bounds/identity guards, in-flight writes, old-slot reuse, original file/revision, failed move, stale session\n";
    link.Connect();
    n::PortalLights.Reset();
    constexpr std::uint8_t watch=1;
    Check(link.peer.Queue(a::Type::PortalWatch,{&watch,1}),"LEGO color subscription");
    link.colors.clear(); link.Pump([&]{return !link.colors.empty();});
    Check(link.colors==a::Bytes(10,0),"LEGO initial colors");
    const std::array<std::uint8_t,32> color{0x55,6,0xc0,1,3,21,43,65};
    n::PortalLights.Apply(color,a::Now()/1000);
    link.colors.clear(); link.Pump([&]{return !link.colors.empty();});
    Check(link.colors[0]==4 && link.colors[7]==21 && link.colors[8]==43 && link.colors[9]==65,"LEGO live colors");
    link.Disconnect(); n::PortalLights.Reset();
    std::cout<<"PASS LEGO live colors: native pad order, fades/flashes, disabled areas, optional subscriber, reset\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
