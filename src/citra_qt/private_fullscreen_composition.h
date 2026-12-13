// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <QGuiApplication>
#include <QVariant>
#include <QWidget>
#include <QWindow>
#ifdef _WIN32
#include <qpa/qplatformwindow_p.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace DoubleShot {
struct FullscreenCompositionResult {
    bool applied{}, failed{}, qt_border{}, frame_refreshed{};
    std::uint32_t before{}, after{}, error{};
    int client_width{}, client_height{}, inset_left{}, inset_top{}, inset_right{}, inset_bottom{};
};
inline constexpr auto FullscreenFrameToken = "DoubleShotFullscreenNativeFrame";
inline constexpr auto FullscreenBorderOwned = "DoubleShotFullscreenQtBorderOwned";

inline void ClearFullscreenComposition(QWidget* host) {
#ifdef _WIN32
    if (!host || host->isFullScreen() ||
        QGuiApplication::platformName() != QStringLiteral("windows")) return;
    host->setProperty(FullscreenFrameToken, QVariant{});
    if (host->property(FullscreenBorderOwned).toBool() && host->windowHandle()) {
        if (auto* native = host->windowHandle()->nativeInterface<QNativeInterface::Private::QWindowsWindow>())
            native->setHasBorderInFullScreen(false);
    }
    host->setProperty(FullscreenBorderOwned, QVariant{});
#else
    (void)host;
#endif
}

// Register the border with Qt before applying the native frame. Qt uses this
// flag to recognize the inset client rectangle as fullscreen, and to restore
// the saved normal-window style. A raw WS_BORDER bit is not sufficient.
inline FullscreenCompositionResult EnsureFullscreenComposition(QWidget* host,
                                                              bool known_open_gl = false) {
    FullscreenCompositionResult result;
#ifdef _WIN32
    if (!host || !host->windowHandle() ||
        QGuiApplication::platformName() != QStringLiteral("windows")) return result;
    if (!host->isFullScreen()) { ClearFullscreenComposition(host); return result; }
    bool open_gl = known_open_gl || host->windowHandle()->surfaceType() == QSurface::OpenGLSurface;
    if (!open_gl) {
        for (auto* surface : host->findChildren<QWidget*>(QStringLiteral("AzaharPresentationSurface")))
            if (surface->window() == host && surface->windowHandle() &&
                surface->windowHandle()->surfaceType() == QSurface::OpenGLSurface) open_gl = true;
    }
    if (!open_gl) return result;
    const auto handle = reinterpret_cast<HWND>(host->windowHandle()->winId());
    if (!IsWindow(handle)) { result.failed = true; result.error = ERROR_INVALID_WINDOW_HANDLE; return result; }
    auto* native = host->windowHandle()->nativeInterface<QNativeInterface::Private::QWindowsWindow>();
    if (!native) { result.failed = true; result.error = ERROR_NOT_SUPPORTED; return result; }
    result.before = static_cast<std::uint32_t>(GetWindowLongPtrW(handle, GWL_STYLE));
    result.after = result.before;
    const auto token = static_cast<qulonglong>(reinterpret_cast<quintptr>(handle));
    if (native->hasBorderInFullScreen() && (result.before & WS_BORDER) &&
        host->property(FullscreenFrameToken).toULongLong() == token) return result;

    native->setHasBorderInFullScreen(true);
    result.qt_border = native->hasBorderInFullScreen();
    host->setProperty(FullscreenBorderOwned, true);
    host->setProperty(FullscreenFrameToken, QVariant::fromValue(token));
    if (!(GetWindowLongPtrW(handle, GWL_STYLE) & WS_BORDER)) {
        SetLastError(ERROR_SUCCESS);
        const auto previous = SetWindowLongPtrW(handle, GWL_STYLE,
            static_cast<LONG_PTR>(result.before | WS_BORDER));
        result.error = GetLastError();
        if (!previous && result.error) result.failed = true;
    }
    if (!result.failed) {
        // Realize the cached style once per fullscreen/native-style generation.
        // The outer rectangle, z order and foreground activation are unchanged.
        result.frame_refreshed = SetWindowPos(handle, nullptr, 0, 0, 0, 0,
            SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
            SWP_NOOWNERZORDER | SWP_NOACTIVATE) != FALSE;
        if (!result.frame_refreshed) { result.error = GetLastError(); result.failed = true; }
    }
    result.after = static_cast<std::uint32_t>(GetWindowLongPtrW(handle, GWL_STYLE));
    RECT frame{}, client{};POINT origin{0,0};
    GetWindowRect(handle, &frame);GetClientRect(handle, &client);ClientToScreen(handle, &origin);
    result.client_width = client.right;result.client_height = client.bottom;
    result.inset_left = origin.x - frame.left;result.inset_top = origin.y - frame.top;
    result.inset_right = frame.right - origin.x - client.right;
    result.inset_bottom = frame.bottom - origin.y - client.bottom;
    result.failed = result.failed || !result.qt_border || !(result.after & WS_BORDER) ||
        result.inset_left < 1 || result.inset_top < 1 || result.inset_right < 1 ||
        result.inset_bottom < 1 || !host->isFullScreen();
    if (result.failed) {
        if (!result.error) result.error = ERROR_INVALID_DATA;
        host->setProperty(FullscreenFrameToken, QVariant{});
    }
    result.applied = !result.failed;
#else
    (void)host;(void)known_open_gl;
#endif
    return result;
}
}
