// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "common/double_shot.h"
#include "core/frontend/framebuffer_layout.h"

namespace DoubleShot {
inline std::atomic_uint PcRemoteFrames{}, PcRestoredFrames{};
inline std::atomic_bool PcHadRemote{};
inline Layout::FramebufferLayout PcPresentationLayout(const Layout::FramebufferLayout& saved,
                                                     bool connected) {
    if (!connected) {
        if (PcHadRemote && saved.bottom_screen_enabled) ++PcRestoredFrames;
        return saved;
    }
    PcHadRemote = true;
    auto top = Layout::SingleFrameLayout(saved.width, saved.height, false, !saved.is_rotated);
    top.render_3d_mode = saved.render_3d_mode;
    if (top.top_screen_enabled && !top.bottom_screen_enabled) ++PcRemoteFrames;
    return top;
}

inline bool ShowPcSecondaryWindow() {
    return !Connected.load();
}
} // namespace DoubleShot
