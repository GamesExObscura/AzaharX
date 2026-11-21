// Copyright AzaharX contributors
// Licensed under GPLv2 or any later version. Refer to license.txt.
#pragma once

#include <optional>
#include <QString>

namespace PokemonTransfer {

struct Game {
    QString code;
    QString name;
};

struct Session {
    Game game;
    QString source_rom;
    QString source_save;
    QString original_save_hash;
    QString working_rom;
    QString working_save;
};

// All writes except an explicit export stay inside the selected emulator profile.
Game InspectRom(const QString& path);
QString FindMatchingSave(const QString& rom);
Session Stage(const QString& profile, const QString& rom, const QString& save);
std::optional<Session> Load(const QString& profile);
QString Export(const QString& profile, const QString& destination);
QString HashFile(const QString& path);
QString Destination(const QString& profile);
QString SetDestination(const QString& profile, const QString& path);

} // namespace PokemonTransfer
