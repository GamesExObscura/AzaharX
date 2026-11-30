// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QDirIterator>
#include <map>
#include "citra_qt/uisettings.h"
#include "common/logging/log.h"
#include "common/file_util.h"
#include "core/file_sys/ncch_container.h"
#include "core/hle/service/am/am.h"
#include "core/loader/loader.h"
#include "core/loader/smdh.h"

namespace DoubleShot {
inline std::vector<Service::AM::GridTitle> ReadGridTitles(
    const QVector<UISettings::GameDir>& directories) {
    std::map<u64,Service::AM::GridTitle> titles;
    for (const auto& directory:directories) {
        if (directory.path==QStringLiteral("INSTALLED") || directory.path==QStringLiteral("SYSTEM"))
            continue;
        QDirIterator files(directory.path,QStringList{QStringLiteral("*.3ds"),QStringLiteral("*.cci"),
                           QStringLiteral("*.cxi"),QStringLiteral("*.app")},
                           QDir::Files|QDir::Readable|QDir::NoSymLinks,
                           directory.deep_scan?QDirIterator::Subdirectories:QDirIterator::NoIteratorFlags);
        while (files.hasNext()) {
            const auto path=files.next().toStdString();
            FileSys::NCCHContainer container(path);
            if (container.Load()!=Loader::ResultStatus::Success) continue;
            const u64 id=container.ncch_header.program_id;
            if (((id>>32)!=0x00040000 && (id>>32)!=0x00040002) || !container.ncch_header.is_executable || titles.contains(id))
                continue;
            std::vector<u8> icon;
            if (container.LoadSectionExeFS("icon",icon)!=Loader::ResultStatus::Success ||
                icon.size()<sizeof(Loader::SMDH)) continue;
            const auto version=static_cast<u16>(
                *reinterpret_cast<const u16_le*>(&container.exheader_header.codeset_info.flags.remaster_version)<<10);
            titles.emplace(id,Service::AM::GridTitle{id,
                u64(container.ncch_header.content_size)*container.ncch_header.GetContentUnitSize(),
                version,path});
        }
    }
    std::vector<Service::AM::GridTitle> result;
    for (auto& [id,title]:titles) result.push_back(std::move(title));
    return result;
}
inline void RefreshGridTitleCatalog(const QVector<UISettings::GameDir>& directories) {
    auto titles=ReadGridTitles(directories);
    LOG_INFO(Frontend,"Native HOME: {} read-only grid titles registered",titles.size());
    Service::AM::SetGridTitles(std::move(titles));
}
}
