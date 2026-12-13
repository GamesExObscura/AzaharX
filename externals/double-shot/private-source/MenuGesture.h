// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace doubleshot::device {
struct MenuEvent { bool menu{}, home{}; };
class MenuGesture {
public:
    MenuEvent Poll(bool home, std::uint64_t now) {
        MenuEvent event;
        if (now < last_) { Reset(); }
        last_ = now;
        if (home && !home_) { pressed_ = now; consumed_ = false; }
        if ((home || home_) && !consumed_ && now - pressed_ >= HoldUs) {
            event.menu = true; consumed_ = true;
        }
        if (!home && home_ && !consumed_) event.home = true;
        home_ = home;
        return event;
    }
    void Reset() { home_ = consumed_ = false; pressed_ = last_ = 0; }
    static constexpr std::uint64_t HoldUs = 5'000'000;
private:
    bool home_{}, consumed_{};
    std::uint64_t pressed_{}, last_{};
};
}
