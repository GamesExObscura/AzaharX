// Copyright AzaharX contributors
// Licensed under GPLv2 or any later version. Refer to license.txt.
#include <exception>
#include <optional>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QProgressDialog>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>
#include "citra_qt/pokemon_transfer_dialog.h"
#include "citra_qt/pokemon_transfer_files.h"

namespace PokemonTransfer {
bool SelectDsCartridge(QWidget* parent, const QString& profile) {
    std::optional<Session> current;
    try {
        current = Load(profile);
    } catch (const std::exception&) {
        // An invalid previous session must not prevent choosing a game.
    }
    const auto initial = current ? current->working_rom
                                : QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const auto rom = QFileDialog::getOpenFileName(parent, QStringLiteral("Set DS Cartridge"),
                                                 initial, QStringLiteral("DS games (*.nds)"));
    if (rom.isEmpty()) return false;

    QString save;
    try {
        InspectRom(rom);
        if (current && (QFileInfo(rom) == QFileInfo(current->working_rom) ||
                        QFileInfo(rom) == QFileInfo(current->source_rom))) {
            return true;
        }
        save = FindMatchingSave(rom);
        if (save.isEmpty()) {
            const auto name = QFileInfo(rom).completeBaseName() + QStringLiteral(".sav");
            QMessageBox::warning(parent, QStringLiteral("Set DS Cartridge"),
                QStringLiteral("Could not find %1. Put the matching save beside the .nds file "
                               "or in a saves folder beside it, then select the game again.").arg(name));
            return false;
        }
    } catch (const std::exception& error) {
        QMessageBox::warning(parent, QStringLiteral("Set DS Cartridge"), QString::fromUtf8(error.what()));
        return false;
    }

    QFutureWatcher<QString> watcher;
    QProgressDialog progress(QStringLiteral("Setting DS cartridge…"), {}, 0, 0, parent);
    progress.setCancelButton(nullptr);
    progress.setWindowModality(Qt::WindowModal);
    QObject::connect(&watcher, &QFutureWatcher<QString>::finished, &progress, &QDialog::accept);
    watcher.setFuture(QtConcurrent::run([profile, rom, save] {
        try {
            Stage(profile, rom, save);
            return QString{};
        } catch (const std::exception& error) {
            return QString::fromUtf8(error.what());
        }
    }));
    progress.exec();
    watcher.waitForFinished();
    const auto error = watcher.result();
    if (!error.isEmpty()) {
        QMessageBox::warning(parent, QStringLiteral("Set DS Cartridge"), error);
        return false;
    }
    return true;
}
} // namespace PokemonTransfer
