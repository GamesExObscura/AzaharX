// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <functional>
#include <utility>
#include <QApplication>
#include <QCursor>
#include <QLayout>
#include <QMainWindow>
#include <QMenuBar>
#include <QPointer>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace DoubleShot {
// A small owned native tool window sits above the fullscreen render child.
// Showing/hiding it never changes the canvas or recreates its swapchain.
class FullscreenMenu final : public QObject {
public:
    struct Input { QPoint cursor; QWidget* under_pointer{}; bool popup{}; };
    using Trace = std::function<void(const char*, const char*)>;
    FullscreenMenu(QMainWindow* main, QWidget* render, QWidget* secondary,
                   QMenuBar* original, Trace trace = {})
        : QObject(main), main_(main), candidates_{main, render, secondary},
          original_(original), trace_(std::move(trace)) {
        setObjectName(QStringLiteral("DoubleShotFullscreenMenu-20261209.23"));
    }
    Input Capture() const {
        const auto position = QCursor::pos();
        QWidget* under = nullptr;
#ifdef _WIN32
        POINT native{};
        if (GetCursorPos(&native)) {
            const auto hit = WindowFromPoint(native);
            if (child_ && child_->isVisible() && Eligible(host_)) {
                const auto bar = reinterpret_cast<HWND>(child_->winId());
                if (hit == bar || IsChild(bar, hit)) under = host_;
            }
            for (auto* window : candidates_) {
                if (under) break;
                if (!Eligible(window)) continue;
                const auto handle = reinterpret_cast<HWND>(window->winId());
                if (hit == handle || IsChild(handle, hit)) { under = window; break; }
            }
        }
#else
        const auto* widget = QApplication::widgetAt(position);
        for (auto* window : candidates_) {
            if (Eligible(window) && widget &&
                (widget == window || window->isAncestorOf(widget))) { under = window; break; }
        }
#endif
        return {position, under, QApplication::activePopupWidget() != nullptr};
    }
    void Update(bool running) { Update(running, Capture()); }
    void Update(bool running, const Input& input) {
        if (!running) { Hide(); return; }
        QWidget* target = input.popup && Eligible(host_) ? host_.data() : nullptr;
        if (!target && Eligible(input.under_pointer)) target = input.under_pointer;
        if (!target) { Hide(); return; }
        const auto point = target->mapFromGlobal(input.cursor);
        const int height = std::max(24, original_->sizeHint().height());
        const bool at_edge = point.x() >= 0 && point.x() < target->width() &&
                             point.y() >= 0 && point.y() < height + 4;
        if (!at_edge && !input.popup) { Hide(); return; }
        Attach(target);
        const QRect area(target->mapToGlobal(QPoint(0, 0)), QSize(target->width(), height));
        if (current_->geometry() != area) current_->setGeometry(area);
        if (!current_->isVisible()) {
            current_->show();
            if (trace_) trace_("show pointer", Name(host_));
        }
    }
    QMenuBar* CurrentBar() const { return current_; }
    QWidget* Host() const { return host_; }
private:
    static bool Eligible(const QWidget* window) {
        return window && window->isVisible() && !window->isMinimized() && window->isFullScreen();
    }
    const char* Name(const QWidget* window) const {
        return window == candidates_[0] ? "main" : window == candidates_[1] ? "render" : "secondary";
    }
    void Hide() {
        if (current_) {
            if (current_->isVisible()) {
                current_->hide();
                if (trace_) trace_("hide", Name(host_));
            }
        }
    }
    void Attach(QWidget* target) {
        if (host_ == target) return;
        Hide();
        host_ = target;
        const auto flags = Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus;
        if (!child_) {
            child_ = new QMenuBar(target);
            child_->setObjectName(QStringLiteral("DoubleShotFullscreenMenuOverlay"));
            child_->setNativeMenuBar(false);
            child_->addActions(original_->actions());
        }
        child_->setParent(target, flags);
        child_->setAttribute(Qt::WA_ShowWithoutActivating);
        child_->setFocusPolicy(Qt::NoFocus);
        child_->hide();
        current_ = child_;
        if (trace_) trace_("attach", Name(target));
    }
    QMainWindow* main_;
    std::array<QWidget*,3> candidates_;
    QMenuBar* original_;
    QPointer<QMenuBar> child_, current_;
    QPointer<QWidget> host_;
    Trace trace_;
};
}
