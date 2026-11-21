// Copyright AzaharX contributors
// Licensed under GPLv2 or any later version. Refer to license.txt.
#include <algorithm>
#include <array>
#include <stdexcept>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>
#include <QtEndian>
#include "citra_qt/pokemon_transfer_files.h"

namespace PokemonTransfer {
namespace {
[[noreturn]] void Fail(const QString& text) {
    throw std::runtime_error(text.toUtf8().constData());
}

Game FromCode(const QString& code) {
    const QString languages = QStringLiteral("JOFIDSK");
    if (code.size() != 4 || !languages.contains(code[3])) {
        Fail(QStringLiteral("This is not a supported Gen 5 Pokémon game."));
    }
    const auto prefix = code.left(3);
    if (prefix == QStringLiteral("IRB")) return {code, QStringLiteral("Pokémon Black")};
    if (prefix == QStringLiteral("IRA")) return {code, QStringLiteral("Pokémon White")};
    if (prefix == QStringLiteral("IRE")) return {code, QStringLiteral("Pokémon Black 2")};
    if (prefix == QStringLiteral("IRD")) return {code, QStringLiteral("Pokémon White 2")};
    Fail(QStringLiteral("Poké Transporter accepts Black, White, Black 2 and White 2. "
                        "Pearl and the other Gen 4 games must first transfer into Gen 5."));
}

QString Child(const QString& root, const QString& relative) {
    const QString base = QDir(root).absolutePath();
    const QString result = QDir::cleanPath(QDir(base).filePath(relative));
    if (!result.startsWith(base + QLatin1Char('/'))) Fail(QStringLiteral("Invalid transfer path."));
    return result;
}

void CheckInside(const QString& root, const QString& path) {
    const QString base = QFileInfo(root).canonicalFilePath();
    const QString resolved = QFileInfo(path).canonicalFilePath();
    if (base.isEmpty() || resolved.isEmpty() || !resolved.startsWith(base + QLatin1Char('/'))) {
        Fail(QStringLiteral("The transfer path leaves this emulator profile."));
    }
}

void Parent(const QString& root, const QString& path) {
    const QString parent = QFileInfo(path).absolutePath();
    // Check the closest existing ancestor before creating any directories.
    QString ancestor = parent;
    while (!QFileInfo::exists(ancestor)) {
        const QString next = QFileInfo(ancestor).absolutePath();
        if (next == ancestor) Fail(QStringLiteral("Cannot resolve the transfer folder."));
        ancestor = next;
    }
    if (QFileInfo(ancestor).canonicalFilePath() != QFileInfo(root).canonicalFilePath()) {
        CheckInside(root, ancestor);
    }
    if (!QDir().mkpath(parent)) Fail(QStringLiteral("Cannot create the transfer folder."));
    CheckInside(root, parent);
    if (QFileInfo::exists(path)) CheckInside(root, path);
}

QByteArray ReadSave(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() != 524288) {
        Fail(QStringLiteral("Select a raw 512 KiB Gen 5 .sav file. Other save containers "
                            "must first be exported as a raw save by their emulator."));
    }
    const QByteArray data = file.readAll();
    if (data.size() != 524288 || data == QByteArray(524288, '\0') ||
        data == QByteArray(524288, '\xff')) {
        Fail(QStringLiteral("The save is empty or could not be read completely."));
    }
    return data;
}

void Write(const QString& path, const QByteArray& data) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        Fail(QStringLiteral("Could not save %1.").arg(QFileInfo(path).fileName()));
    }
}

void CopyRom(const QString& source, const QString& destination) {
    QFile input(source);
    QSaveFile output(destination);
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) {
        Fail(QStringLiteral("Could not open the game copy."));
    }
    const auto original_size = input.size();
    const auto original_time = QFileInfo(source).lastModified();
    qint64 copied = 0;
    while (!input.atEnd()) {
        const QByteArray block = input.read(1024 * 1024);
        if (block.isEmpty() || output.write(block) != block.size()) {
            Fail(QStringLiteral("The game copy failed. Check free disk space."));
        }
        copied += block.size();
    }
    if (copied != original_size || QFileInfo(source).size() != original_size ||
        QFileInfo(source).lastModified() != original_time || !output.commit()) {
        Fail(QStringLiteral("The game changed or could not be copied completely."));
    }
}

QString Token() {
    return QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss-")) +
           QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString Manifest(const QString& root) {
    return Child(root, QStringLiteral("pokemon-transfer/session.json"));
}

void SaveSession(const QString& root, const Session& session) {
    QJsonObject object{{QStringLiteral("version"), 1},
                       {QStringLiteral("game_code"), session.game.code},
                       {QStringLiteral("source_rom"), session.source_rom},
                       {QStringLiteral("source_save"), session.source_save},
                       {QStringLiteral("original_save_sha256"), session.original_save_hash}};
    const auto path = Manifest(root);
    Parent(root, path);
    Write(path, QJsonDocument(object).toJson());
}
} // namespace

QString HashFile(const QString& path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) {
        Fail(QStringLiteral("Could not read %1.").arg(QFileInfo(path).fileName()));
    }
    return QString::fromLatin1(hash.result().toHex());
}

Game InspectRom(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 0x160) {
        Fail(QStringLiteral("Could not read a DS game header."));
    }
    const auto header = file.read(0x160);
    if (header.size() != 0x160) Fail(QStringLiteral("The DS game header could not be read completely."));
    const Game game = FromCode(QString::fromLatin1(header.mid(12, 4)));
    quint16 crc = 0xFFFF;
    for (int i = 0; i < 0x15E; ++i) {
        crc ^= static_cast<quint8>(header[i]);
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xA001 : 0);
    }
    if (crc != qFromLittleEndian<quint16>(header.constData() + 0x15E)) {
        Fail(QStringLiteral("The DS game header checksum is invalid."));
    }
    return game;
}

QString FindMatchingSave(const QString& rom) {
    const QFileInfo info(rom);
    const QString name = info.completeBaseName() + QStringLiteral(".sav");
    for (const auto& candidate : {info.dir().filePath(name),
                                 info.dir().filePath(QStringLiteral("saves/") + name)}) {
        if (QFileInfo::exists(candidate)) return candidate;
    }
    return {};
}

Session Stage(const QString& profile, const QString& rom, const QString& save) {
    const Game game = InspectRom(rom);
    const QByteArray data = ReadSave(save);
    Session session{game, QFileInfo(rom).absoluteFilePath(), QFileInfo(save).absoluteFilePath(),
                    QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()),
                    Child(profile, QStringLiteral("sdmc/roms/nds/") + game.code + QStringLiteral(".nds")),
                    Child(profile, QStringLiteral("sdmc/roms/nds/saves/") + game.code + QStringLiteral(".sav"))};
    if (QFileInfo::exists(session.working_save) || QFileInfo::exists(session.working_rom)) {
        Fail(QStringLiteral("A working copy of this game already exists. Use that copy, "
                            "or export it and move it out of the working folder before attaching again."));
    }
    if (!QDir().mkpath(profile)) Fail(QStringLiteral("Cannot create the emulator profile."));
    const QString backup = Child(profile, QStringLiteral("pokemon-transfer/backups/") +
                                  Token() + QLatin1Char('-') + game.code + QStringLiteral(".sav"));
    Parent(profile, backup);
    Write(backup, data);
    Parent(profile, session.working_rom);
    Parent(profile, session.working_save);
    bool copied_rom = false, copied_save = false;
    try {
        CopyRom(rom, session.working_rom);
        copied_rom = true;
        Write(session.working_save, data);
        copied_save = true;
        SaveSession(profile, session);
    } catch (...) {
        if (copied_save) QFile::remove(session.working_save);
        if (copied_rom) QFile::remove(session.working_rom);
        throw;
    }
    return session;
}

std::optional<Session> Load(const QString& profile) {
    const auto path = Manifest(profile);
    if (!QFileInfo::exists(path)) return std::nullopt;
    CheckInside(profile, path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 65536) Fail(QStringLiteral("Cannot read the transfer session."));
    QJsonParseError error;
    const auto object = QJsonDocument::fromJson(file.readAll(), &error).object();
    if (error.error != QJsonParseError::NoError || object.value(QStringLiteral("version")).toInt() != 1) {
        Fail(QStringLiteral("The transfer session is invalid."));
    }
    Session session;
    session.game = FromCode(object.value(QStringLiteral("game_code")).toString());
    session.source_rom = object.value(QStringLiteral("source_rom")).toString();
    session.source_save = object.value(QStringLiteral("source_save")).toString();
    session.original_save_hash = object.value(QStringLiteral("original_save_sha256")).toString();
    if (!QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(session.original_save_hash).hasMatch()) {
        Fail(QStringLiteral("The transfer session fingerprint is invalid."));
    }
    session.working_rom = Child(profile, QStringLiteral("sdmc/roms/nds/") + session.game.code + QStringLiteral(".nds"));
    session.working_save = Child(profile, QStringLiteral("sdmc/roms/nds/saves/") + session.game.code + QStringLiteral(".sav"));
    CheckInside(profile, session.working_rom);
    CheckInside(profile, session.working_save);
    if (InspectRom(session.working_rom).code != session.game.code) Fail(QStringLiteral("The working game does not match this session."));
    ReadSave(session.working_save);
    return session;
}

QString Export(const QString& profile, const QString& destination) {
    auto session = Load(profile);
    if (!session) Fail(QStringLiteral("Attach a DS game and save first."));
    const QString target = QFileInfo(destination).absoluteFilePath();
    if (QFileInfo(target) == QFileInfo(session->working_save)) Fail(QStringLiteral("Choose a location outside the working save."));
    const bool original = QFileInfo(target) == QFileInfo(session->source_save);
    if (original && (!QFileInfo::exists(target) || HashFile(target) != session->original_save_hash)) {
        Fail(QStringLiteral("The original save changed since it was attached. Export under a new "
                            "filename so the newer save is preserved."));
    }
    const auto data = ReadSave(session->working_save);
    QString backup;
    if (QFileInfo::exists(target)) {
        backup = target + QStringLiteral(".before-azaharx-") + Token() + QStringLiteral(".bak");
        if (!QFile::copy(target, backup) || HashFile(backup) != HashFile(target)) {
            Fail(QStringLiteral("Could not back up the destination save. Nothing was exported."));
        }
    }
    Write(target, data);
    if (original) {
        session->original_save_hash = HashFile(target);
        SaveSession(profile, *session);
    }
    return backup;
}

QString Destination(const QString& profile) {
    QFile file(Child(profile, QStringLiteral("pokemon-transfer/destination.txt")));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16384) return {};
    return QString::fromUtf8(file.readAll()).trimmed();
}

QString SetDestination(const QString& profile, const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) Fail(QStringLiteral("Cannot read the 3DS game."));
    QByteArray header = file.read(0x200);
    if (header.size() != 0x200) Fail(QStringLiteral("The 3DS cartridge header is incomplete."));
    if (header.mid(0x100, 4) == QByteArrayLiteral("NCSD")) {
        const quint64 offset = static_cast<quint64>(qFromLittleEndian<quint32>(header.constData()+0x120))*0x200;
        if (offset > static_cast<quint64>(file.size()) || !file.seek(static_cast<qint64>(offset))) Fail(QStringLiteral("Invalid 3DS cartridge."));
        header = file.read(0x200);
    } else {
        Fail(QStringLiteral("Choose a decrypted 3DS cartridge image (.cci or .3ds)."));
    }
    if (header.size() != 0x200 || header.mid(0x100, 4) != QByteArrayLiteral("NCCH")) Fail(QStringLiteral("Select a decrypted CCI/3DS/CXI game."));
    const quint64 id = qFromLittleEndian<quint64>(header.constData()+0x118);
    constexpr std::array<quint64, 8> games{0x0004000000055D00ULL, 0x0004000000055E00ULL,
        0x000400000011C400ULL, 0x000400000011C500ULL, 0x0004000000164800ULL,
        0x0004000000175E00ULL, 0x00040000001B5000ULL, 0x00040000001B5100ULL};
    if (std::find(games.begin(), games.end(), id) == games.end()) Fail(QStringLiteral("Choose X, Y, Omega Ruby, Alpha Sapphire, Sun, Moon, Ultra Sun or Ultra Moon."));
    if (!(static_cast<quint8>(header[0x18F]) & 4)) Fail(QStringLiteral("The destination game must be decrypted."));
    if (!QDir().mkpath(profile)) Fail(QStringLiteral("Cannot create the emulator profile."));
    const auto stored = Child(profile, QStringLiteral("pokemon-transfer/destination.txt"));
    Parent(profile, stored);
    const auto absolute = QFileInfo(path).absoluteFilePath();
    Write(stored, absolute.toUtf8());
    return absolute;
}
} // namespace PokemonTransfer
