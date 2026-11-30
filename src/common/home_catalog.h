// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <span>
#include <string>
#include <vector>
#include "common/common_types.h"

namespace HomeCatalog {
constexpr u64 SelectorId = 0x000400000D534800;
constexpr std::size_t Capacity = 240;
inline bool IsGame(u64 id) { return (id >> 32) == 0x00040000 || (id >> 32) == 0x00040002; }
inline bool IsHomeArchive(u32 id) {
    return id==0x82 || id==0x8f || id==0x98 || id==0xa1 || id==0xa9 || id==0xb1;
}
inline bool IsHomeProgram(u64 id) {
    return (id>>32)==0x00040030 && (id&0xff)==2 && IsHomeArchive((id>>8)&0xffff);
}
inline std::string Hex(u64 id, unsigned width=16) {
    char result[17];
    std::snprintf(result,sizeof(result),"%0*llX",width,static_cast<unsigned long long>(id));
    return result;
}
struct State {
    std::string root;
    std::vector<u64> visible;
    std::vector<u32> counts;
    u32 active{};
};
inline std::mutex StateMutex;
inline State Current;
inline std::atomic<int> Requested{-1};
inline State Snapshot() { std::lock_guard lock(StateMutex); return Current; }
inline void Set(State state) {
    std::ranges::sort(state.visible);
    std::lock_guard lock(StateMutex);
    Current=std::move(state);
}
inline void Clear() { Set({}); Requested=-1; }
inline std::string RouteExt(std::string original,u32 media,u32 high,u32 low) {
    const auto state=Snapshot();
    return !state.root.empty() && media==1 && high==0 && IsHomeArchive(low)
        ? state.root+"/sd/"+Hex(low,8)+"/" : original;
}
inline std::string RouteSystem(std::string original,u32 high,u32 low) {
    const auto state=Snapshot();
    return !state.root.empty() && high==0 && (low&0xffff0000)==0x00020000 &&
           IsHomeArchive(low&0xffff) ? state.root+"/nand/"+Hex(low,8)+"/" : original;
}
inline std::vector<u64> VisibleTo(std::span<const u64> ids,u64 caller,u8 media) {
    auto result=std::vector<u64>(ids.begin(),ids.end());
    const auto state=Snapshot();
    if (state.root.empty() || media!=1 || !IsHomeProgram(caller)) return result;
    std::erase_if(result,[&](u64 id){ return IsGame(id) && id!=SelectorId &&
        !std::ranges::binary_search(state.visible,id); });
    return result;
}
inline std::vector<u64> DiscoveryIds(std::span<const u64> original,std::span<const u64> local,u64 caller) {
    const auto state=Snapshot();
    if (state.root.empty() || !IsHomeProgram(caller)) return {original.begin(),original.end()};
    auto result=VisibleTo(original,caller,1);
    for (u64 id:local) if (id==SelectorId || std::ranges::binary_search(state.visible,id)) result.push_back(id);
    std::ranges::sort(result);
    result.erase(std::unique(result.begin(),result.end()),result.end());
    return result;
}
inline bool Request(u32 index,u64 caller) {
    const auto state=Snapshot();
    if (caller!=SelectorId || state.root.empty() || index>=state.counts.size()) return false;
    int expected=-1;
    return Requested.compare_exchange_strong(expected,static_cast<int>(index));
}
inline std::vector<std::vector<u64>> Assign(std::span<const u64> ids,
                                           std::vector<std::vector<u64>> banks) {
    if (banks.empty()) banks.emplace_back();
    for (const u64 id:ids) {
        if (!IsGame(id) || id==SelectorId) continue;
        if (std::ranges::any_of(banks,[&](const auto& bank){return std::ranges::find(bank,id)!=bank.end();}))
            continue;
        auto bank=std::ranges::find_if(banks,[](const auto& items){return items.size()<Capacity;});
        if (bank==banks.end()) { banks.emplace_back(); bank=std::prev(banks.end()); }
        bank->push_back(id);
    }
    return banks;
}
}
