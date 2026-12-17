// SPDX-License-Identifier: MIT
#pragma once
#include <QMessageBox>
#include <QPushButton>
namespace doubleshot::desktop {
inline int ChooseDevice(QWidget* owner,bool gamepadSaved){
    QMessageBox dialog(owner);
    dialog.setWindowTitle(QStringLiteral("Set up Double Shot"));
    dialog.setText(QStringLiteral("Choose your device"));
    auto* handheld=dialog.addButton(QStringLiteral("Handheld PC"),QMessageBox::ActionRole);
    auto* gamepad=dialog.addButton(QStringLiteral("GamePad"),QMessageBox::ActionRole);
    auto* off=dialog.addButton(QStringLiteral("Turn off Double Shot"),QMessageBox::ActionRole);
    dialog.addButton(QMessageBox::Cancel);
    dialog.setDefaultButton(gamepadSaved?gamepad:handheld);
    dialog.setStyleSheet(QStringLiteral(
        "QMessageBox { background-color: #0b294d; }"
        "QLabel { color: #f2f8ff; background-color: transparent; }"
        "QPushButton { color: #ffffff; background-color: #155f9d; border: 1px solid #589bd0; border-radius: 5px; padding: 10px 18px; min-width: 95px; }"
        "QPushButton:hover, QPushButton:focus { color: #ffffff; background-color: #216da9; border: 2px solid #b5e6ff; }"));
    dialog.exec();
    return dialog.clickedButton()==handheld?0:dialog.clickedButton()==gamepad?1:dialog.clickedButton()==off?2:-1;
}
}
