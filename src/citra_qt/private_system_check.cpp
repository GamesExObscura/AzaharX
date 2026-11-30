// SPDX-License-Identifier: GPL-2.0-or-later
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include "common/file_util.h"
#include "core/file_sys/title_metadata.h"
#include "core/hle/service/am/am.h"
#include "core/hle/service/fs/archive.h"
#include "core/loader/loader.h"
#include "core/system_titles.h"
#include "citra_qt/private_system_check.h"
using namespace Qt::StringLiterals;

int VerifyPrivateSystemFiles(const QString& user, const QString& report) {
    if (user.isEmpty() || report.isEmpty() || !FileUtil::IsDirectory(user.toStdString())) return 2;
    auto root = user.toStdString();
    if (root.back() != '/' && root.back() != '\\') root += '/';
    FileUtil::SetUserPath(root);
    const auto installed = Core::AreSystemTitlesInstalled();
    QJsonObject result{{u"native_old3ds_installed"_s, installed.first},
                       {u"native_new3ds_installed"_s, installed.second},
                       {u"user_directory"_s, user}};
    bool old_ready = false;
    bool new_ready = false;
    for (const auto set : {Core::SystemTitleSet::Old3ds, Core::SystemTitleSet::New3ds}) {
        QJsonArray titles;
        bool complete = true;
        // The user's imported system is USA. Do not require unrelated regions.
        for (const u64 id : Core::GetSystemTitleIds(set, 1)) {
            const auto metadata = Service::AM::GetTitleMetadataPath(Service::FS::MediaType::NAND, id);
            FileSys::TitleMetadata tmd;
            const bool parsed = tmd.Load(metadata) == Loader::ResultStatus::Success &&
                                tmd.GetTitleID() == id && tmd.GetContentCount() > 0;
            QJsonObject title{{u"title_id"_s, QString::number(id, 16).rightJustified(16, QLatin1Char('0'))},
                              {u"metadata_valid"_s, parsed}};
            QJsonArray contents;
            bool files_valid = parsed;
            if (parsed) {
                title[u"version"_s] = tmd.GetTitleVersion();
                for (std::size_t index = 0; index < tmd.GetContentCount(); ++index) {
                    const auto path = Service::AM::GetTitleContentPath(Service::FS::MediaType::NAND, id, index);
                    const bool exists = FileUtil::Exists(path);
                    const auto actual = exists ? FileUtil::GetSize(path) : 0;
                    const auto expected = tmd.GetContentSizeByIndex(index);
                    const bool valid = exists && actual >= expected;
                    files_valid &= valid || tmd.GetContentOptional(index);
                    contents.append(QJsonObject{{u"path"_s, QString::fromStdString(path)},
                        {u"expected_bytes"_s, static_cast<qint64>(expected)},
                        {u"actual_bytes"_s, static_cast<qint64>(actual)}, {u"valid"_s, valid},
                        {u"optional"_s, tmd.GetContentOptional(index)}});
                }
            }
            title[u"contents"_s] = contents;
            title[u"contents_present"_s] = files_valid;
            complete &= files_valid;
            titles.append(title);
        }
        const bool old = set == Core::SystemTitleSet::Old3ds;
        result[old ? u"old3ds"_s : u"new3ds"_s] = titles;
        result[old ? u"old3ds_complete"_s : u"new3ds_complete"_s] = complete;
        (old ? old_ready : new_ready) = complete;
    }
    const auto home = Core::GetHomeMenuNcchPath(1);
    result[u"home_menu"_s] = QString::fromStdString(home);
    result[u"home_menu_present"_s] = FileUtil::Exists(home);
    QSaveFile output(report);
    if (!output.open(QIODevice::WriteOnly)) return 2;
    if (output.write(QJsonDocument(result).toJson()) < 0 || !output.commit()) return 2;
    return old_ready && FileUtil::Exists(home) ? 0 : 1;
}
