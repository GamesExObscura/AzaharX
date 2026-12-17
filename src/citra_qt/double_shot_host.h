// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <functional>
class QMenu;
class QWidget;
namespace Core { class System; }
namespace DoubleShot {
bool VerifySkylanderSlots();
bool VerifyDisplayHandoff();
bool VerifyInputMapping();
bool VerifyCameraRouting();
void InstallHost(QMenu& file, QMenu& tools, QWidget& owner, Core::System& system,
                 std::function<void(bool)> presentation_changed);
}
