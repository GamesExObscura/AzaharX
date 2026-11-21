// Copyright AzaharX contributors
// Licensed under GPLv2 or any later version. Refer to license.txt.
#include <catch2/catch_test_macros.hpp>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>
#include "citra_qt/pokemon_transfer_files.h"

namespace {
void Write(const QString& path, const QByteArray& data) {
    REQUIRE(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write(data) == data.size());
}
QByteArray Header(const char* code) {
    QByteArray data(0x200, '\0');
    data.replace(12, 4, code, 4);
    quint16 crc = 0xFFFF;
    for (int i=0; i<0x15E; ++i) {
        crc ^= static_cast<quint8>(data[i]);
        for (int b=0; b<8; ++b) crc=(crc>>1)^((crc&1)?0xA001:0);
    }
    qToLittleEndian(crc, data.data()+0x15E);
    return data;
}
struct Fixture {
    QTemporaryDir dir;
    QString rom = dir.filePath(QStringLiteral("source/black2.nds"));
    QString save = dir.filePath(QStringLiteral("source/black2.sav"));
    QString profile = dir.filePath(QStringLiteral("private"));
    Fixture() { REQUIRE(dir.isValid()); Write(rom, Header("IREO")); Write(save, QByteArray(524288, '\x42')); }
};
}

TEST_CASE("Transfer accepts Gen 5 identities and validates DS headers", "[pokemon-transfer]") {
    Fixture f;
    for (const auto* code : {"IRBO","IRAO","IREO","IRDO","IREJ","IRDF","IRBK"}) {
        Write(f.rom, Header(code));
        REQUIRE(PokemonTransfer::InspectRom(f.rom).code == QString::fromLatin1(code));
    }
    Write(f.rom, Header("APAE"));
    REQUIRE_THROWS(PokemonTransfer::InspectRom(f.rom));
    auto corrupt = Header("IREO"); corrupt[0] = 'x'; Write(f.rom, corrupt);
    REQUIRE_THROWS(PokemonTransfer::InspectRom(f.rom));
    REQUIRE(PokemonTransfer::FindMatchingSave(f.rom) == f.save);
}

TEST_CASE("Transfer stages copies and refuses to replace a working save", "[pokemon-transfer]") {
    Fixture f;
    const auto original = PokemonTransfer::HashFile(f.save);
    const auto session = PokemonTransfer::Stage(f.profile, f.rom, f.save);
    REQUIRE(session.game.code == QStringLiteral("IREO"));
    REQUIRE(PokemonTransfer::HashFile(session.working_save) == original);
    REQUIRE(PokemonTransfer::HashFile(f.save) == original);
    REQUIRE(PokemonTransfer::Load(f.profile)->working_save == session.working_save);
    REQUIRE(QDir(f.profile+QStringLiteral("/pokemon-transfer/backups")).entryList({QStringLiteral("*.sav")},QDir::Files).size() == 1);
    Write(session.working_save, QByteArray(524288, '\x43'));
    REQUIRE_THROWS(PokemonTransfer::Stage(f.profile, f.rom, f.save));
    REQUIRE(PokemonTransfer::HashFile(f.save) == original);
    REQUIRE(PokemonTransfer::HashFile(session.working_save) != original);
}

TEST_CASE("Transfer rejects invalid saves before creating working files", "[pokemon-transfer]") {
    Fixture f;
    Write(f.save, QByteArray(512, 'x'));
    REQUIRE_THROWS(PokemonTransfer::Stage(f.profile, f.rom, f.save));
    REQUIRE_FALSE(QFileInfo::exists(f.profile));
    Write(f.save, QByteArray(524288, '\xff'));
    REQUIRE_THROWS(PokemonTransfer::Stage(f.profile, f.rom, f.save));
}

TEST_CASE("Export protects a save changed by another emulator", "[pokemon-transfer]") {
    Fixture f;
    const auto session = PokemonTransfer::Stage(f.profile, f.rom, f.save);
    Write(session.working_save, QByteArray(524288, '\x43'));
    Write(f.save, QByteArray(524288, '\x44'));
    const auto newer = PokemonTransfer::HashFile(f.save);
    REQUIRE_THROWS(PokemonTransfer::Export(f.profile, f.save));
    REQUIRE(PokemonTransfer::HashFile(f.save) == newer);
    const auto destination = f.dir.filePath(QStringLiteral("exported.sav"));
    REQUIRE(PokemonTransfer::Export(f.profile, destination).isEmpty());
    REQUIRE(PokemonTransfer::HashFile(destination) == PokemonTransfer::HashFile(session.working_save));
}

TEST_CASE("Export backs up existing files and supports later exports", "[pokemon-transfer]") {
    Fixture f;
    const auto session = PokemonTransfer::Stage(f.profile, f.rom, f.save);
    const auto original = PokemonTransfer::HashFile(f.save);
    Write(session.working_save, QByteArray(524288, '\x43'));
    const auto backup = PokemonTransfer::Export(f.profile, f.save);
    REQUIRE(PokemonTransfer::HashFile(backup) == original);
    REQUIRE(PokemonTransfer::HashFile(f.save) == PokemonTransfer::HashFile(session.working_save));
    Write(session.working_save, QByteArray(524288, '\x44'));
    REQUIRE_FALSE(PokemonTransfer::Export(f.profile, f.save).isEmpty());
    REQUIRE(PokemonTransfer::HashFile(f.save) == PokemonTransfer::HashFile(session.working_save));
}

TEST_CASE("Transfer rejects manipulated session paths and fingerprints", "[pokemon-transfer]") {
    Fixture f;
    PokemonTransfer::Stage(f.profile, f.rom, f.save);
    const auto path = f.profile + QStringLiteral("/pokemon-transfer/session.json");
    QFile input(path); REQUIRE(input.open(QIODevice::ReadOnly));
    auto object = QJsonDocument::fromJson(input.readAll()).object(); input.close();
    object[QStringLiteral("game_code")] = QStringLiteral("../../other");
    Write(path, QJsonDocument(object).toJson());
    REQUIRE_THROWS(PokemonTransfer::Load(f.profile));
    object[QStringLiteral("game_code")] = QStringLiteral("IREO");
    object[QStringLiteral("original_save_sha256")] = QStringLiteral("invalid");
    Write(path, QJsonDocument(object).toJson());
    REQUIRE_THROWS(PokemonTransfer::Load(f.profile));
}

TEST_CASE("Destination selection validates game identity and encryption", "[pokemon-transfer]") {
    Fixture f;
    QByteArray header(0x200, '\0'); header.replace(0x100,4,"NCCH",4);
    qToLittleEndian<quint64>(0x00040000001B5100ULL, header.data()+0x118);
    header[0x18F]=4;
    QByteArray cartridge(0x400,'\0'); cartridge.replace(0x100,4,"NCSD",4);
    qToLittleEndian<quint32>(2,cartridge.data()+0x120);
    const auto path=f.dir.filePath(QStringLiteral("ultramoon.cci"));
    Write(path, cartridge+header);
    REQUIRE(PokemonTransfer::SetDestination(f.profile,path) == path);
    REQUIRE(PokemonTransfer::Destination(f.profile) == path);
    header[0x18F]=0; Write(path,cartridge+header);
    REQUIRE_THROWS(PokemonTransfer::SetDestination(f.profile,path));
    header[0x18F]=4; qToLittleEndian<quint64>(0x0004000000055F00ULL,header.data()+0x118); Write(path,cartridge+header);
    REQUIRE_THROWS(PokemonTransfer::SetDestination(f.profile,path));
    Write(path,cartridge.left(0x110));
    REQUIRE_THROWS(PokemonTransfer::SetDestination(f.profile,path));
}
