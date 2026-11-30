// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <set>
#include <cstring>
#include <stdexcept>
#include <QActionGroup>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QCryptographicHash>
#include <QUuid>
#include "common/home_catalog.h"
#include "citra_qt/grid_title_catalog.h"
#include "core/file_sys/archive_extsavedata.h"
#include "core/file_sys/archive_systemsavedata.h"

namespace DoubleShot::Catalogs {
struct Config {
    std::vector<std::vector<u64>> banks;
    u32 active=0;
    bool unwrap=true;
    bool alphabetic=true;
};
inline QString Base() {
    if (qEnvironmentVariableIsSet("DOUBLE_SHOT_LOOPBACK_CODE")) {
        const auto test=qEnvironmentVariable("DOUBLE_SHOT_CATALOG_TEST_ROOT");
        if (!test.isEmpty()) return test;
    }
    return QString::fromStdString(FileUtil::GetUserPath(FileUtil::UserPath::ConfigDir))+QStringLiteral("home-catalogs");
}
inline QByteArray Read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot read HOME catalog file: "+path.toStdString());
    return file.readAll();
}
inline void Write(const QString& path,const QByteArray& data) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) throw std::runtime_error("Cannot create catalog directory");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit())
        throw std::runtime_error("Cannot save HOME catalog file: "+path.toStdString());
}
inline Config Load() {
    Config config;
    const QString path=Base()+QStringLiteral("/catalogs.json");
    if (!QFile::exists(path)) return config;
    QJsonParseError error;
    const auto doc=QJsonDocument::fromJson(Read(path),&error);
    const auto object=doc.object();
    if (error.error!=QJsonParseError::NoError || object[QStringLiteral("version")].toInt()!=1 ||
        !object[QStringLiteral("banks")].isArray()) throw std::runtime_error("Unsupported or invalid HOME catalog configuration; original retained");
    std::set<u64> seen;
    for (const auto& value:object[QStringLiteral("banks")].toArray()) {
        if (!value.isArray() || value.toArray().size()>HomeCatalog::Capacity)
            throw std::runtime_error("Invalid HOME catalog bank");
        std::vector<u64> bank;
        for (const auto& item:value.toArray()) {
            bool ok=false;const auto id=item.toString().toULongLong(&ok,16);
            if (!ok || !HomeCatalog::IsGame(id) || id==HomeCatalog::SelectorId || !seen.insert(id).second)
                throw std::runtime_error("Invalid or duplicate HOME catalog title ID");
            bank.push_back(id);
        }
        config.banks.push_back(std::move(bank));
    }
    config.active=object[QStringLiteral("active")].toInt(0);
    config.unwrap=object[QStringLiteral("auto_unwrap")].toBool(true);
    config.alphabetic=object[QStringLiteral("alphabetic")].toBool(true);
    if (config.banks.empty() || config.active>=config.banks.size())
        throw std::runtime_error("Invalid active HOME catalog");
    return config;
}
inline void Save(const Config& config) {
    QJsonArray banks;
    for (const auto& items:config.banks) {
        QJsonArray bank;
        for (auto id:items) bank.push_back(QString::fromStdString(HomeCatalog::Hex(id)));
        banks.push_back(bank);
    }
    Write(Base()+QStringLiteral("/catalogs.json"),QJsonDocument(QJsonObject{{QStringLiteral("version"),1},{QStringLiteral("active"),static_cast<int>(config.active)},
        {QStringLiteral("auto_unwrap"),config.unwrap},{QStringLiteral("alphabetic"),config.alphabetic},
        {QStringLiteral("banks"),banks}}).toJson());
}
inline QString TitleName(const Service::AM::GridTitle& title) {
    FileSys::NCCHContainer container(title.path);
    std::vector<u8> icon;
    if (container.Load()==Loader::ResultStatus::Success &&
        container.LoadSectionExeFS("icon",icon)==Loader::ResultStatus::Success &&
        icon.size()==sizeof(Loader::SMDH)) {
        Loader::SMDH smdh;std::memcpy(&smdh,icon.data(),sizeof(smdh));
        const auto& name=smdh.titles[1].short_title;
        const auto length=std::ranges::find(name,char16_t{})-name.begin();
        const auto text=QString::fromUtf16(name.data(),length).simplified();
        if (!text.isEmpty()) return text;
    }
    return QFileInfo(QString::fromStdString(title.path)).completeBaseName();
}
inline std::vector<Service::AM::GridTitle> Titles(const QVector<UISettings::GameDir>& directories) {
    auto titles=ReadGridTitles(directories);
    const auto installed=QString::fromStdString(Service::AM::GetMediaTitlePath(Service::FS::MediaType::SDMC));
    for (const auto& high:{QStringLiteral("00040000"),QStringLiteral("00040002")}) {
        QDir entries(installed+high);
        for (const auto& low:entries.entryList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks)) {
            bool ok=false;const QString fullId=high+low;const auto id=fullId.toULongLong(&ok,16);
            if (!ok || !FileUtil::Exists(Service::AM::GetTitleMetadataPath(Service::FS::MediaType::SDMC,id))) continue;
            const auto path=Service::AM::GetTitleContentPath(Service::FS::MediaType::SDMC,id);
            FileSys::NCCHContainer ncch(path);
            if (ncch.Load()!=Loader::ResultStatus::Success) continue;
            auto found=std::ranges::find(titles,id,&Service::AM::GridTitle::id);
            const Service::AM::GridTitle title{id,FileUtil::GetSize(path),0,path};
            if (found==titles.end()) titles.push_back(title); else *found=title;
        }
    }
    std::map<u64,QString> labels;
    for (const auto& title:titles) labels.emplace(title.id,TitleName(title).toCaseFolded());
    std::ranges::sort(titles,[&](const auto& left,const auto& right){
        const auto order=QString::compare(labels[left.id],labels[right.id],Qt::CaseSensitive);
        return order==0?left.id<right.id:order<0;
    });
    return titles;
}
inline Config Synchronize(std::span<const Service::AM::GridTitle> titles) {
    auto config=Load();
    std::vector<u64> ids;
    for (const auto& title:titles) ids.push_back(title.id);
    if (config.alphabetic) {
        std::size_t split=0;
        if (titles.size()>HomeCatalog::Capacity) for (std::size_t i=0;i<titles.size();++i) {
            const auto name=TitleName(titles[i]).toCaseFolded();
            if (name.startsWith(QStringLiteral("luigi")) && name.contains(QStringLiteral("mansion")) &&
                i+1<=HomeCatalog::Capacity) split=i+1;
        }
        config.banks.clear();
        if (split) {
            config.banks.emplace_back(ids.begin(),ids.begin()+split);
            std::vector<u64> rest(ids.begin()+split,ids.end());
            auto remaining=HomeCatalog::Assign(rest,{});
            config.banks.insert(config.banks.end(),remaining.begin(),remaining.end());
        } else config.banks=HomeCatalog::Assign(ids,{});
        if (config.active>=config.banks.size()) config.active=0;
    } else config.banks=HomeCatalog::Assign(ids,std::move(config.banks));
    Save(config);
    return config;
}
inline void CopyTree(const QString& source,const QString& destination) {
    if (!QDir(source).exists()) return;
    if (QFileInfo(source).isSymLink() || QFileInfo(source).isJunction()) throw std::runtime_error("HOME state symlinks are not supported");
    if (!QDir().mkpath(destination)) throw std::runtime_error("Cannot create HOME state directory");
    for (const auto& entry:QDir(source).entryInfoList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden)) {
        if (entry.isSymLink() || entry.isJunction()) throw std::runtime_error("HOME state contains a symlink; source retained");
        const QString target=destination+QStringLiteral("/")+entry.fileName();
        if (entry.isDir()) CopyTree(entry.filePath(),target);
        else if (!QFile::copy(entry.filePath(),target)) throw std::runtime_error("Cannot copy private HOME state");
    }
}
inline QString StateRoot(u32 index) { return Base()+QStringLiteral("/state/catalog-%1").arg(index+1,4,10,QChar(u'0')); }
inline void Initialize(u32 index) {
    const auto target=StateRoot(index);
    if (QFileInfo(target).isSymLink() || QFileInfo(target).isJunction())
        throw std::runtime_error("HOME bank is a reparse point; original retained");
    if (QDir(target).exists()) return;
    const QString stage=target+QStringLiteral(".initializing-")+QUuid::createUuid().toString(QUuid::Id128);
    if (!QDir().mkpath(stage)) throw std::runtime_error("Cannot create catalog staging directory");
    HomeCatalog::Clear();
    for (u32 id:{0x82,0x8f,0x98,0xa1,0xa9,0xb1}) {
        const auto ext=FileSys::GetExtDataPathFromId(FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir),id);
        CopyTree(QString::fromStdString(ext),stage+QStringLiteral("/sd/")+QString::fromStdString(HomeCatalog::Hex(id,8)));
        const auto sys=FileSys::GetSystemSaveDataPath(
            FileSys::GetSystemSaveDataContainerPath(FileUtil::GetUserPath(FileUtil::UserPath::NANDDir)),
            FileSys::ConstructSystemSaveDataBinaryPath(0,0x20000|id));
        CopyTree(QString::fromStdString(sys),stage+QStringLiteral("/nand/")+QString::fromStdString(HomeCatalog::Hex(0x20000|id,8)));
    }
    if (!QDir().rename(stage,target)) throw std::runtime_error("Cannot commit private HOME state; staging retained");
}
inline u64 Get64(const QByteArray& data,int offset) {
    u64 value=0;for (unsigned i=0;i<8;++i) value|=u64(static_cast<u8>(data[offset+i]))<<(8*i);return value;
}
inline int Get16(const QByteArray& data,int offset) {
    return static_cast<s16>(static_cast<u8>(data[offset])|(static_cast<u8>(data[offset+1])<<8));
}
inline void Put(QByteArray& data,int offset,u64 value,int bytes) {
    for (int i=0;i<bytes;++i) data[offset+i]=static_cast<char>(value>>(8*i));
}
inline void Unwrap(const QString& root,std::span<const Service::AM::GridTitle> selected) {
    for (u32 region:{0x82,0x8f,0x98,0xa1,0xa9,0xb1}) {
        const QString folder=root+QStringLiteral("/sd/")+QString::fromStdString(HomeCatalog::Hex(region,8))+QStringLiteral("/user/");
        if (!QFile::exists(folder+QStringLiteral("SaveData.dat"))) continue;
        auto save=Read(folder+QStringLiteral("SaveData.dat"));
        auto cache=Read(folder+QStringLiteral("Cache.dat"));
        auto icons=Read(folder+QStringLiteral("CacheD.dat"));
        if ((save.size()!=0x2da0 && save.size()!=0x2cb0) || static_cast<u8>(save[0])!=4 ||
            cache.size()!=8+360*16 || cache[0]!=1 || icons.size()!=360*sizeof(Loader::SMDH))
            throw std::runtime_error("Unknown HOME layout/cache format; automatic unwrap refused, data retained");
        std::set<u64> visible;
        for (const auto& title:selected) visible.insert(title.id);
        std::set<int> occupied{1};
        const QString launcherPath=root+QStringLiteral("/nand/")+QString::fromStdString(HomeCatalog::Hex(0x20000|region,8))+QStringLiteral("/Launcher.dat");
        if (QFile::exists(launcherPath)) {
            const auto launcher=Read(launcherPath);
            if (launcher.size()!=0x2490 && launcher.size()!=0x2558)
                throw std::runtime_error("Unknown HOME Launcher layout; original retained");
            for (int i=0;i<360;++i) if (Get64(launcher,8+8*i)!=~u64{} && launcher[0x106a+i]==char(0xff)) {
                const int position=Get16(launcher,0xd9a+2*i);
                if (position<0 || position>=360) throw std::runtime_error("Invalid HOME system icon position");
                occupied.insert(position);
            }
        }
        for (int i=0;i<360;++i) {
            const u64 id=Get64(save,8+8*i);
            if (HomeCatalog::IsGame(id) && !visible.contains(id)) {
                Put(save,8+8*i,~u64{},8);Put(save,0xcb0+2*i,0xffff,2);save[0xf80+i]=char(0xff);
            } else if (id!=~u64{} && save[0xf80+i]==char(0xff)) occupied.insert(Get16(save,0xcb0+2*i));
            if (static_cast<u8>(save[0xb48+i])>1) throw std::runtime_error("Invalid HOME wrap flags; original retained");
            save[0xb48+i]=0;
            const u64 cached=Get64(cache,8+16*i);
            if (HomeCatalog::IsGame(cached) && !visible.contains(cached) && Get16(cache,20+16*i)==1)
                Put(cache,8+16*i,~u64{},8);
        }
        for (const auto& title:selected) {
            int slot=-1,cacheSlot=-1,empty=-1,cacheEmpty=-1;
            for (int i=0;i<360;++i) {
                const auto id=Get64(save,8+8*i),cached=Get64(cache,8+16*i);
                if (id==title.id) slot=i;
                if (id==~u64{} && empty<0) empty=i;
                if (cached==title.id && Get16(cache,20+16*i)==1) cacheSlot=i;
                if (cached==~u64{} && cacheEmpty<0) cacheEmpty=i;
            }
            if (slot<0) {
                if (empty<0) throw std::runtime_error("HOME layout has no spare icon slots; source retained");
                slot=empty;int position=0;
                while (occupied.contains(position) && position<360) ++position;
                if (position>=360) throw std::runtime_error("HOME layout is full");
                Put(save,8+8*slot,title.id,8);Put(save,0xcb0+2*slot,position,2);
                save[0xf80+slot]=char(0xff);occupied.insert(position);
            }
            if (cacheSlot<0) cacheSlot=cacheEmpty;
            if (cacheSlot<0) throw std::runtime_error("HOME icon cache is full");
            FileSys::NCCHContainer ncch(title.path);
            std::vector<u8> icon;
            if (ncch.Load()!=Loader::ResultStatus::Success ||
                ncch.LoadSectionExeFS("icon",icon)!=Loader::ResultStatus::Success || icon.size()!=sizeof(Loader::SMDH))
                throw std::runtime_error("Unable to cache HOME title icon; original retained");
            Put(cache,8+16*cacheSlot,title.id,8);Put(cache,16+16*cacheSlot,title.version,4);
            Put(cache,20+16*cacheSlot,1,4);
            std::memcpy(icons.data()+cacheSlot*sizeof(Loader::SMDH),icon.data(),icon.size());
        }
        for (const auto& item:std::vector<std::pair<QString,QByteArray>>{{QStringLiteral("SaveData.dat"),save},{QStringLiteral("Cache.dat"),cache},{QStringLiteral("CacheD.dat"),icons}}) {
            if (Read(folder+item.first)==item.second) continue;
            const QString before=folder+item.first+QStringLiteral(".before-catalog-preparation");
            if (!QFile::exists(before) && !QFile::copy(folder+item.first,before))
                throw std::runtime_error("Cannot preserve HOME layout backup");
            Write(folder+item.first,item.second);
        }
    }
}
inline void Prepare(const QVector<UISettings::GameDir>& directories) {
    HomeCatalog::Clear();
    auto titles=Titles(directories);
    if (std::ranges::any_of(titles,[](const auto& title){return title.id==HomeCatalog::SelectorId;}))
        throw std::runtime_error("HOME Catalogs utility ID conflicts with a game; original files unchanged");
    auto config=Synchronize(titles);
    const QString utility=QCoreApplication::applicationDirPath()+QStringLiteral("/home-catalogs.cxi");
    FileSys::NCCHContainer selector(utility.toStdString());
    if (selector.Load()!=Loader::ResultStatus::Success || selector.ncch_header.program_id!=HomeCatalog::SelectorId)
        throw std::runtime_error("HOME Catalogs utility missing or invalid");
    const Service::AM::GridTitle app{HomeCatalog::SelectorId,FileUtil::GetSize(utility.toStdString()),0,utility.toStdString()};
    std::vector<Service::AM::GridTitle> selected;
    HomeCatalog::State state;
    state.root=StateRoot(config.active).toStdString();state.active=config.active;
    for (const auto& bank:config.banks) {
        u32 count=0;
        for (u64 id:bank) {
            const auto found=std::ranges::find(titles,id,&Service::AM::GridTitle::id);
            if (found!=titles.end()) {
                ++count;
                if (state.counts.size()==config.active) { state.visible.push_back(id);selected.push_back(*found); }
            }
        }
        state.counts.push_back(count);
    }
    selected.insert(selected.begin(),app);titles.push_back(app);
    Initialize(config.active);
    if (config.unwrap) Unwrap(StateRoot(config.active),selected);
    HomeCatalog::Set(state);
    Service::AM::SetGridTitles(std::move(titles));
    LOG_INFO(Frontend,"Native HOME: {} read-only grid titles registered",state.visible.size());
    LOG_INFO(Frontend,"HOME catalogs: bank {}/{}; {} games; auto_unwrap={}; isolated HOME state ready",
        config.active+1,config.banks.size(),state.visible.size(),config.unwrap);
}
inline void Select(u32 index) {
    auto config=Load();
    if (index>=config.banks.size()) throw std::runtime_error("Invalid HOME catalog selection");
    config.active=index;Save(config);
}
inline bool Verify() {
    try {
        const auto output=qEnvironmentVariable("DOUBLE_SHOT_CATALOG_TEST_ROOT");
        if (output.isEmpty() || !qEnvironmentVariableIsSet("DOUBLE_SHOT_LOOPBACK_CODE")) return false;
        std::vector<u64> ids;
        for (u64 i=1;i<=418;++i) ids.push_back(0x0004000000000000|(i<<8));
        const auto banks=HomeCatalog::Assign(ids,{});
        if (banks.size()!=2 || banks[0].size()!=240 || banks[1].size()!=178 || HomeCatalog::Assign(ids,banks)!=banks)
            return false;
        HomeCatalog::Set({"test",banks[0],{240,178},0});
        const std::vector<u64> owned{ids[0],ids.back()};
        auto local=ids;local.push_back(HomeCatalog::SelectorId);
        if (HomeCatalog::VisibleTo(ids,0x0004003000008f02,1).size()!=240 ||
            HomeCatalog::DiscoveryIds(owned,local,0x0004003000008f02).size()!=241 ||
            HomeCatalog::DiscoveryIds(owned,local,ids[0])!=owned ||
            HomeCatalog::VisibleTo(ids,ids[0],1)!=ids || HomeCatalog::VisibleTo(ids,0x0004003000008f02,0)!=ids ||
            HomeCatalog::RouteExt("original",1,0,0x8f)!="test/sd/0000008F/" ||
            HomeCatalog::RouteExt("original",1,0,0x1234)!="original" ||
            HomeCatalog::RouteSystem("original",0,0x2008f)!="test/nand/0002008F/" ||
            HomeCatalog::RouteSystem("original",0,0x10017)!="original" ||
            HomeCatalog::Request(1,ids[0]) || HomeCatalog::Request(2,HomeCatalog::SelectorId)) return false;
        HomeCatalog::Clear();
        QVector<UISettings::GameDir> dirs;
        for (const auto& path:qEnvironmentVariable("DOUBLE_SHOT_CATALOG_GAME_DIRS").split(QChar(u'|')))
            if (!path.isEmpty()) dirs.push_back({path,true,true});
        const auto titles=Titles(dirs);
        if (titles.size()<4) return false;
        Config config;config.alphabetic=false;config.banks.resize(2);
        QJsonArray all;
        for (std::size_t i=0;i<titles.size();++i) {
            config.banks[i%2].push_back(titles[i].id);
            all.push_back(QString::fromStdString(HomeCatalog::Hex(titles[i].id)));
        }
        Save(config);
        const auto original=QString::fromStdString(FileSys::GetExtDataPathFromId(
            FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir),0x8f))+QStringLiteral("user/SaveData.dat");
        const auto before=Read(original);
        Prepare(dirs);
        const QString state0=StateRoot(0)+QStringLiteral("/sd/0000008F/user/SaveData.dat");
        const auto binary=FileSys::ConstructExtDataBinaryPath(0,0,0x8f);
        const auto sdRoot=FileSys::GetExtDataContainerPath(FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir),false);
        const auto nandRoot=FileSys::GetExtDataContainerPath(FileUtil::GetUserPath(FileUtil::UserPath::NANDDir),true);
        if (QString::fromStdString(FileSys::GetExtSaveDataPath(sdRoot,binary))!=StateRoot(0)+QStringLiteral("/sd/0000008F/") ||
            QString::fromStdString(FileSys::GetExtSaveDataPath(nandRoot,binary)).startsWith(StateRoot(0))) return false;
        const auto prepared=Read(state0);
        for (int i=0;i<360;++i) if (prepared[0xb48+i]!=0) return false;
        for (u64 id:config.banks[0]) {
            bool present=false;
            for (int i=0;i<360;++i) present|=Get64(prepared,8+i*8)==id;
            if (!present) return false;
        }
        Select(1);Prepare(dirs);Select(0);Prepare(dirs);
        if (Read(original)!=before || Read(state0)!=prepared || Load().active!=0) return false;
        auto invalid=prepared;invalid[0]=9;Write(state0,invalid);
        bool refused=false;
        try {Unwrap(StateRoot(0),{});} catch(const std::exception&) {refused=true;}
        const bool untouched=Read(state0)==invalid;
        Write(state0,prepared);
        if (!refused || !untouched) return false;
        Write(output+QStringLiteral("/fixture.json"),QJsonDocument(QJsonObject{
            {QStringLiteral("status"),QStringLiteral("PASS")},{QStringLiteral("synthetic_titles"),418},
            {QStringLiteral("synthetic_bank_sizes"),QJsonArray{240,178}},
            {QStringLiteral("actual_titles"),all},{QStringLiteral("original_home_unchanged"),true},
            {QStringLiteral("banks_keep_layouts"),true},{QStringLiteral("unwrapped"),true},
            {QStringLiteral("unknown_format_refused"),true}}).toJson());
        HomeCatalog::Clear();
        qInfo("HOME catalogs: 418-title partition, caller/path isolation, actual icon preparation, wrap flags and bank persistence PASS");
        return true;
    } catch(const std::exception& error) {qWarning("HOME catalog fixture: %s",error.what());return false;}
}
}
