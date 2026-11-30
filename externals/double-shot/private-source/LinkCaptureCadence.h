// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>
namespace gamepad::capture_cadence {
constexpr std::int64_t Period=33333, Slack=1000;
constexpr bool Due(std::int64_t now,std::int64_t next) { return now+Slack>=next; }
constexpr std::int64_t Advance(std::int64_t now,std::int64_t next) {
    return (next+Period<now?now:next)+Period;
}
inline bool Verify() {
    unsigned old_count=0,new_count=0;
    std::int64_t old_next=0,new_next=0;
    for (unsigned i=0;i<360;++i) {
        const auto now=1000000+std::int64_t(i)*Period+(i%2?0:500);
        if (now>=old_next) { ++old_count; old_next=now+Period; }
        if (Due(now,new_next)) { ++new_count; new_next=Advance(now,new_next); }
    }
    if (old_count>=250 || new_count!=360) return false;
    unsigned count60=0; new_next=1000000;
    for (unsigned i=0;i<720;++i) {
        const auto now=1000000+std::int64_t(i)*16667+(i%2?0:400);
        if (Due(now,new_next)) { ++count60; new_next=Advance(now,new_next); }
    }
    return count60>=359 && count60<=361 && !Due(1000000,1002000) &&
        Advance(2000000,1000000)==2033333 && !Due(2001000,2033333);
}
}
