// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <functional>
#include <utility>
#include <QApplication>
#include <QBoxLayout>
#include <QCursor>
#include <QEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPointer>
#include <QSet>
#include <QVector>
#include "private_fullscreen_composition.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace DoubleShot {
// Use Qt's ordinary menu layout, never an overlapping graphics/widget window.
// Keep the drawable's global rectangle fixed while its parent viewport reserves
// the menu band. The native parent clips the drawable without a surface resize,
// mask, reparent, context replacement or desktop-topmost window.
class FullscreenMenu final : public QObject {
public:
    struct Input { QPoint cursor; QWidget* under_pointer{}; bool popup{}; };
    using Trace = std::function<void(const char*, const char*)>;
    FullscreenMenu(QMainWindow* main, QWidget* render, QWidget* secondary,
                   QMenuBar* original, Trace trace = {})
        : QObject(main), candidates_{main, render, secondary}, original_(original),
          trace_(std::move(trace)) {
        setObjectName(QStringLiteral("DoubleShotFullscreenMenu-20261209.23"));
    }
    ~FullscreenMenu() override { Release(); }
    Input Capture() const {
        const auto position = QCursor::pos();
        if (const auto* modal = QApplication::activeModalWidget(); modal && modal->isVisible())
            return {position, nullptr, false};
        QWidget* under = nullptr;
#ifdef _WIN32
        POINT native{};
        if (GetCursorPos(&native)) {
            const auto hit = WindowFromPoint(native);
            for (auto* window : candidates_) {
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
        const auto* popup = QApplication::activePopupWidget();
        return {position, under, popup && popup->isVisible()};
    }
    void Update(bool running) { Update(running, Capture()); }
    void Update(bool running, const Input& input) {
        if (!running) { Release(); return; }
        for (auto* candidate : candidates_) {
            if (!Eligible(candidate)) continue;
            const auto state = EnsureFullscreenComposition(candidate);
            if ((state.applied || state.failed) && trace_) {
                const auto detail = QStringLiteral("style_before=%1 style_after=%2 qt_border=%3 frame=%4 client=%5x%6 insets=%7,%8,%9,%10 error=%11")
                    .arg(state.before, 0, 16).arg(state.after, 0, 16).arg(state.qt_border)
                    .arg(state.frame_refreshed).arg(state.client_width).arg(state.client_height)
                    .arg(state.inset_left).arg(state.inset_top).arg(state.inset_right)
                    .arg(state.inset_bottom).arg(state.error).toUtf8();
                trace_(state.failed ? "Windows OpenGL composition guard failed" :
                                     "Windows OpenGL composition guard applied", detail.constData());
            }
        }
        const bool owned_popup = input.popup && HasVisibleMenu();
        QWidget* target = owned_popup && Eligible(host_) ? host_.data() : nullptr;
        if (!target && Eligible(input.under_pointer)) target = input.under_pointer;
        if (!target) {
            if (Eligible(host_)) HideMenu(); else Release();
            return;
        }
        Attach(target);
        WatchMenus();
        RefreshAvailableArea();
        const auto point = target->mapFromGlobal(input.cursor);
        const int height = std::max(24, current_->sizeHint().height());
        // Include the documented thin native fullscreen border at the screen
        // edge, so moving the pointer fully upward still reveals the menu.
        const bool at_edge = point.x() >= -2 && point.x() < target->width() + 2 &&
                             point.y() >= -2 && point.y() < height + 4;
        if (!at_edge && !InsideVisibleMenu(input.cursor)) { HideMenu(); return; }
        const bool reveal = !current_->isVisible();
        if (reveal) {
            // A previous popup must not leave QMenuBar in menu-navigation mode.
            CloseMenus();
            current_->setActiveAction(nullptr);
            paint_pending_ = true;
        }
        current_->show();
        SyncGeometry();
        if (reveal) {
            current_->repaint();
            if (trace_) trace_("show layout menu", Name());
            TraceGeometry();
        }
    }
    QMenuBar* CurrentBar() const { return current_; }
    QWidget* Host() const { return host_; }
private:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (!closing_menus_ && Eligible(host_) && current_ && current_->isVisible()) {
            if (event->type() == QEvent::MouseMove &&
                (watched == current_ || qobject_cast<QMenu*>(watched))) {
                const auto cursor = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
                if (!InsideBar(cursor) && !InsideVisibleMenu(cursor)) {
                    HideMenu();
                    return true;
                }
                // Keep Qt's existing click handling. Only suppress its automatic
                // top-level menu switching/opening in response to mouse hover.
                if (watched == current_) return true;
            }
            if (watched == current_ &&
                (event->type() == QEvent::HoverMove || event->type() == QEvent::HoverEnter))
                return true;
        }
        if (watched == current_ && event->type() == QEvent::Paint && paint_pending_) {
            paint_pending_ = false;
            if (trace_) trace_("layout menu paint event", Name());
        }
        if ((watched == host_ || watched == viewport_) &&
            (event->type() == QEvent::Resize || event->type() == QEvent::Move ||
             event->type() == QEvent::LayoutRequest)) SyncGeometry();
        return false;
    }
    static bool Eligible(const QWidget* window) {
        return window && window->isVisible() && !window->isMinimized() && window->isFullScreen();
    }
    const char* Name() const {
        return host_ == candidates_[0] ? "main" : host_ == candidates_[1] ? "render" : "secondary";
    }
    void HideMenu() {
        if (!current_) return;
        const bool visible = current_->isVisible();
        CloseMenus();
        current_->hide();
        current_->setActiveAction(nullptr);
        paint_pending_ = false;
        SyncGeometry();
        if (visible && trace_) trace_("hide layout menu", Name());
    }
    QVector<QPointer<QMenu>> Menus() const {
        QVector<QPointer<QMenu>> menus;
        QSet<QMenu*> seen;
        const auto visit = [&](const auto& self, QMenu* menu) -> void {
            if (!menu || seen.contains(menu)) return;
            seen.insert(menu);
            menus.push_back(menu);
            for (auto* action : menu->actions()) self(self, action->menu());
        };
        if (current_)
            for (auto* action : current_->actions()) visit(visit, action->menu());
        return menus;
    }
    bool HasVisibleMenu() const {
        for (const auto& menu : Menus()) if (menu && menu->isVisible()) return true;
        return false;
    }
    bool InsideVisibleMenu(const QPoint& cursor) const {
        for (const auto& menu : Menus())
            if (menu && menu->isVisible() && menu->frameGeometry().adjusted(-2,-2,2,2).contains(cursor))
                return true;
        return false;
    }
    bool InsideBar(const QPoint& cursor) const {
        return current_ && current_->isVisible() &&
            QRect(current_->mapToGlobal(QPoint(0,0)), current_->size())
                .adjusted(-2,-2,2,4).contains(cursor);
    }
    void CloseMenus() {
        if (closing_menus_) return;
        closing_menus_ = true;
        const auto menus = Menus();
        // Close children first. QPointer protects against aboutToHide handlers
        // deleting or rebuilding another menu in the same chain.
        for (auto it = menus.crbegin(); it != menus.crend(); ++it)
            if (*it && (*it)->isVisible()) (*it)->hide();
        closing_menus_ = false;
    }
    void WatchMenus() {
        for (const auto& menu : Menus()) {
            if (!menu) continue;
            bool watched = false;
            for (const auto& existing : watched_menus_) if (existing == menu) { watched = true; break; }
            if (!watched) {
                menu->installEventFilter(this);
                watched_menus_.push_back(menu);
            }
        }
    }
    void SyncGeometry() {
        if (syncing_ || !host_ || !host_->isFullScreen() || !pinned_ || !viewport_ ||
            pinned_->parentWidget() != viewport_) return;
        syncing_ = true;
        if (host_->layout()) host_->layout()->activate();
        // Use the stable area sampled BEFORE changing menu visibility. During
        // a layout pass the row and viewport resize in separate steps; adding
        // a new row height to an old viewport size would resize the drawable
        // twice and recreate the very transition we are avoiding.
        const auto origin = viewport_->mapFromGlobal(host_->mapToGlobal(available_.topLeft()));
        const auto size = available_.size() + (host_->size() - available_host_size_);
        const QRect area(origin, size);
        if (pinned_->geometry() != area) pinned_->setGeometry(area);
        syncing_ = false;
    }
    void RefreshAvailableArea() {
        if (syncing_ || !host_ || !pinned_ || !viewport_ ||
            pinned_->parentWidget() != viewport_) return;
        syncing_ = true;
        if (host_->layout()) host_->layout()->activate();
        // Compensate only for this menu row; retain status-bar and dock space.
        const int row = current_ && current_->isVisible() ? current_->height() : 0;
        const auto origin = host_->mapFromGlobal(viewport_->mapToGlobal(QPoint(0, -row)));
        available_ = QRect(origin, QSize(viewport_->width(), viewport_->height() + row));
        available_host_size_ = host_->size();
        syncing_ = false;
    }
    void Release() {
        if (!host_) return;
        CloseMenus();
        // QMainWindow::HideFullscreen restores the original menu for windowed
        // mode. Never hide that restored menu from the polling callback.
        if (current_ && (current_ != original_ || host_->isFullScreen())) HideMenu();
        if (current_) current_->removeEventFilter(this);
        for (const auto& menu : watched_menus_) if (menu) menu->removeEventFilter(this);
        watched_menus_.clear();
        host_->removeEventFilter(this);
        if (viewport_) viewport_->removeEventFilter(this);
        // A window-mode change can deliberately move this widget elsewhere.
        // Restoring the old layout must not undo that ownership change.
        if (pinned_ && saved_layout_ && pinned_->parentWidget() == viewport_) {
            saved_layout_->insertWidget(saved_index_, pinned_, saved_stretch_, saved_alignment_);
            saved_layout_->activate();
        }
        pinned_ = nullptr;
        viewport_ = nullptr;
        saved_layout_ = nullptr;
        host_ = nullptr;
        current_ = nullptr;
        paint_pending_ = false;
    }
    void Attach(QWidget* target) {
        if (host_ == target && current_) {
            // A new title can create a new presentation child on the same host.
            if (!pinned_) {
                PinPresentation(target);
                if (viewport_) viewport_->installEventFilter(this);
            }
            return;
        }
        Release();
        host_ = target;
        PinPresentation(target);
        if (target == candidates_[0]) {
            current_ = original_;
        } else {
            const unsigned index = target == candidates_[1] ? 0 : 1;
            if (!bars_[index]) {
                auto* bar = new QMenuBar(target);
                bar->setObjectName(QStringLiteral("DoubleShotFullscreenLayoutMenu"));
                bar->setNativeMenuBar(false);
                bar->setFocusPolicy(Qt::NoFocus);
                bar->hide();
                bar->addActions(original_->actions());
                connect(bar, &QMenuBar::hovered, original_, &QMenuBar::hovered);
                target->layout()->setMenuBar(bar);
                bars_[index] = bar;
            }
            current_ = bars_[index];
        }
        current_->setCursor(Qt::ArrowCursor);
        current_->installEventFilter(this);
        host_->installEventFilter(this);
        if (viewport_) viewport_->installEventFilter(this);
        SyncGeometry();
        if (trace_) trace_("attach standard layout menu", Name());
    }
    void PinPresentation(QWidget* target) {
        QWidget* canvas = target == candidates_[0] ? candidates_[1] :
            target->findChild<QWidget*>(QStringLiteral("AzaharPresentationSurface"));
        if (!canvas || !target->isAncestorOf(canvas) || !canvas->parentWidget()) return;
        auto* layout = qobject_cast<QBoxLayout*>(canvas->parentWidget()->layout());
        if (!layout) return;
        const int index = layout->indexOf(canvas);
        if (index < 0) return;
        pinned_ = canvas;
        viewport_ = canvas->parentWidget();
        saved_layout_ = layout;
        saved_index_ = index;
        saved_stretch_ = layout->stretch(index);
        saved_alignment_ = layout->itemAt(index)->alignment();
        available_ = QRect(target->mapFromGlobal(canvas->mapToGlobal(QPoint(0,0))), canvas->size());
        available_host_size_ = target->size();
        layout->removeWidget(canvas);
    }
    void TraceGeometry() const {
        if (!trace_ || !current_ || !host_) return;
        const auto rect_text = [](const QWidget* widget) {
            if (!widget) return QStringLiteral("none");
            const auto point = widget->mapToGlobal(QPoint(0,0));
            return QStringLiteral("%1,%2,%3,%4").arg(point.x()).arg(point.y())
                .arg(widget->width()).arg(widget->height());
        };
        const auto detail = QStringLiteral("%1 menu=%2 viewport=%3 canvas=%4")
            .arg(QString::fromLatin1(Name()), rect_text(current_), rect_text(viewport_), rect_text(pinned_))
            .toUtf8();
        trace_("layout rectangles", detail.constData());
    }
    std::array<QWidget*,3> candidates_;
    QMenuBar* original_;
    std::array<QPointer<QMenuBar>,2> bars_{};
    QPointer<QWidget> host_, pinned_, viewport_;
    QPointer<QMenuBar> current_;
    QPointer<QBoxLayout> saved_layout_;
    int saved_index_{}, saved_stretch_{};
    Qt::Alignment saved_alignment_{};
    bool syncing_{}, paint_pending_{};
    bool closing_menus_{};
    QVector<QPointer<QMenu>> watched_menus_;
    QRect available_;
    QSize available_host_size_;
    Trace trace_;
};
}
