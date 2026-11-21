// Copyright AzaharX contributors
// Licensed under GPLv2 or any later version. Refer to license.txt.
// Console-only profile preparation and loader verification. No GUI or game execution.
#include <iostream>
#include <cstring>
#include <boost/crc.hpp>
#include <QCoreApplication>
#include <QDir>
#include "citra_qt/pokemon_transfer_files.h"
#include "common/file_util.h"
#include "common/logging/log.h"
#include "core/core.h"
#include "core/file_sys/ncch_container.h"
#include "core/file_sys/archive_other_savedata.h"
#include "core/file_sys/archive_source_sd_savedata.h"
#include "core/file_sys/file_backend.h"
#include "core/hle/service/am/am.h"
#include "core/hle/service/fs/archive.h"
#include "core/loader/loader.h"

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    const auto args=application.arguments();
    try {
        if (args.size()<3) return 2;
        const auto profile=QDir(args[1]).absolutePath();
        QDir().mkpath(profile);
        FileUtil::SetUserPath((profile+QLatin1Char('/')).toStdString());
        Common::Log::Initialize(args[2]==QStringLiteral("verify-save") ? "bank-save-probe.log" : "");
        Common::Log::Start();
        if (args[2]==QStringLiteral("install")) {
            for (int i=3; i<args.size(); ++i) {
                const auto result=Service::AM::InstallCIA(args[i].toStdString());
                if (result!=Service::AM::InstallStatus::Success) {
                    std::cerr << "CIA install failed, status " << static_cast<int>(result) << '\n'; return 3;
                }
            }
        } else if (args[2]==QStringLiteral("stage") && args.size()==5) {
            const auto session=PokemonTransfer::Stage(profile,args[3],args[4]);
            std::cout << "Staged " << session.game.code.toStdString() << "; original save retained.\n";
        } else if (args[2]==QStringLiteral("destination") && args.size()==4) {
            PokemonTransfer::SetDestination(profile,args[3]);
        } else if (args[2]==QStringLiteral("verify-save")) {
            Core::System::GetInstance().InsertCartridge(PokemonTransfer::Destination(profile).toStdString());
            auto source=std::make_shared<FileSys::ArchiveSource_SDSaveData>(FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir));
            FileSys::ArchiveFactory_OtherSaveDataPermitted factory(source);
            for (const auto medium : {1U,2U}) {
                const std::array<u32_le,3> words{medium,0x1B51U,0x00106E00U};
                std::vector<u8> raw(sizeof(words)); std::memcpy(raw.data(),words.data(),raw.size());
                auto archive=factory.Open(FileSys::Path(raw),0x00040000000C9B00ULL);
                if (archive.Failed()) { std::cerr<<"Archive failed "<<std::hex<<archive.Code().raw<<'\n'; return 9; }
                auto file=archive.Unwrap()->OpenFile(FileSys::Path("/main"),FileSys::Mode::ReadOnly());
                if (file.Failed()) { std::cerr<<"File failed "<<std::hex<<file.Code().raw<<'\n'; return 10; }
                std::vector<u8> save(file.Unwrap()->GetSize());
                const auto read=file.Unwrap()->Read(0,save.size(),save.data());
                if (read.Failed() || read.Unwrap()!=save.size()) return 11;
                std::cout<<"Bank archive "<<(medium==1?"SD":"inserted cartridge")<<": opened /main, "<<save.size()<<" bytes.\n";
                file.Unwrap()->Close();
                if (save.size()==445440) {
                    const bool trainer=std::any_of(save.begin()+0x1438,save.begin()+0x1452,[](u8 b){return b!=0;});
                    const u16 hours=static_cast<u16>(save[0x41000]|save[0x41001]<<8);
                    std::cout<<"Ultra Moon state: trainer name present="<<trainer<<", party count="
                             <<static_cast<unsigned>(save[0x1C18])<<", playtime="<<hours<<":"
                             <<static_cast<unsigned>(save[0x41002])<<":"<<static_cast<unsigned>(save[0x41003])<<'\n';
                }
            }
        } else if (args[2]==QStringLiteral("verify")) {
            for (const auto id : {0x00040000000C9B00ULL,0x00040000000C9C00ULL}) {
                const auto path=Service::AM::GetTitleContentPath(Service::FS::MediaType::SDMC,id);
                const auto loader=Loader::GetLoader(path);
                if (!loader) return 4;
                std::vector<u8> code;
                FileSys::NCCHContainer container(path);
                const auto result=container.LoadSectionExeFS(".code",code);
                if (result!=Loader::ResultStatus::Success) return 5;
                const auto bss=(static_cast<u32>(container.exheader_header.codeset_info.bss_size)+0xFFFU)&~0xFFFU;
                code.resize(code.size()+bss,0);
                if (container.ApplyCodePatch(code)!=Loader::ResultStatus::Success) return 5;
                const auto pages=static_cast<u32>(container.exheader_header.codeset_info.text.num_max_pages)+
                    static_cast<u32>(container.exheader_header.codeset_info.ro.num_max_pages)+
                    static_cast<u32>(container.exheader_header.codeset_info.data.num_max_pages);
                if (code.size()!=static_cast<std::size_t>(pages)*4096+bss) {
                    std::cerr << "Patched code size " << code.size() << ", mapped pages " << pages << ", bss " << bss << '\n'; return 8;
                }
                boost::crc_32_type crc; crc.process_bytes(code.data(),code.size());
                const auto expected=id==0x00040000000C9B00ULL ? 0xD373A662U : 0x5F7A0BF9U;
                std::cout << std::hex << id << " patched code CRC32 " << crc.checksum()
                          << std::dec << ", " << code.size() << " bytes\n";
                if (crc.checksum()!=expected) return 6;
            }
            const auto session=PokemonTransfer::Load(profile);
            if (!session) return 7;
            std::cout << "DS working save and session validated. No emulation started.\n";
        } else return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; return 1;
    }
    return 0;
}
