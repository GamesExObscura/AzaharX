// Copyright AzaharX contributors
// Licensed under GPLv2 or any later version. Refer to license.txt.
#pragma once
#include <QString>
class QWidget;

namespace PokemonTransfer {
// Selects only the DS ROM; its matching save is found automatically.
bool SelectDsCartridge(QWidget* parent, const QString& profile);
}
