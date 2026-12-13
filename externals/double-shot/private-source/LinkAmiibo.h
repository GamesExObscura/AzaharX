// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <array>
#include <deque>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace gamepad::link_amiibo {
constexpr bool TagSize(std::size_t size) { return size==532 || size==540 || size==572; }
enum class Family : std::uint8_t { Amiibo, Skylanders, Infinity, Dimensions };
constexpr std::size_t FamilyCount=4;
constexpr unsigned MaxSlots=16;
// Upper capability bit is ignored by older receivers, which keep using slot 0.
constexpr std::uint8_t Skylanders16=0x80;
constexpr std::uint8_t DimensionsPortal=0x40;
constexpr std::array<std::uint8_t,7> DimensionsPads{2,1,3,2,2,3,3};
constexpr unsigned Slots(Family family) {
    switch (family) {
    case Family::Amiibo: return 1;
    case Family::Skylanders: return MaxSlots;
    case Family::Infinity: return 9;
    case Family::Dimensions: return 7;
    }
    return 0;
}
constexpr bool FigureSize(Family family,std::size_t size) {
    switch (family) {
    case Family::Amiibo: return TagSize(size);
    case Family::Skylanders: return size==1024;
    case Family::Infinity: return size==320;
    case Family::Dimensions: return size==180;
    }
    return false;
}
constexpr bool ValidFigure(Family family,unsigned slot,std::size_t bytes) {
    return family!=Family::Amiibo && slot<Slots(family) && (bytes==0 || FigureSize(family,bytes));
}
inline bool SameFigure(Family family,std::span<const std::uint8_t> first,std::span<const std::uint8_t> second) {
    if (!FigureSize(family,first.size()) || first.size()!=second.size()) return false;
    const std::size_t prefix=family==Family::Amiibo?12:family==Family::Dimensions?8:family==Family::Infinity?7:4;
    return std::ranges::equal(first.first(prefix),second.first(prefix));
}
enum class Result : std::uint8_t { Scanned=1, Invalid, NotReady, Busy, EnableReader, Removed };
constexpr std::uint8_t Mask(Family family) { return 1u<<static_cast<unsigned>(family); }
constexpr std::array<std::uint8_t,4> WriteMarker{'D','S','W',1};
constexpr std::size_t WriteMarkerOffset=120;
constexpr std::size_t WriteHeader=10, SaveHeader=16, MacBytes=32;

struct SavedFigure {
    std::uint64_t id{}, revision{};
    std::vector<std::uint8_t> bytes;
};

// One outstanding scan. A disconnect cancels the request and any unsent reply.
class Inbox {
public:
    bool Begin(Family family,unsigned slot,std::span<const std::uint8_t> tag,std::uint64_t id=0,std::uint32_t physical_generation=0) {
        std::lock_guard lock(mutex_);
        if (busy_ || !(family==Family::Amiibo?slot==0 && TagSize(tag.size()):ValidFigure(family,slot,tag.size()))) return false;
        ++ticket_; busy_=true; move_from_=MaxSlots;
        request_=Request{ticket_,family,slot,{tag.begin(),tag.end()},id,MaxSlots,physical_generation};
        pending_slot_=std::pair{family,slot};
        return true;
    }
    struct Request {
        std::uint64_t ticket; Family family; unsigned slot;
        std::vector<std::uint8_t> tag; std::uint64_t id;
        unsigned move_from=MaxSlots;
        std::uint32_t physical_generation{};
    };
    bool BeginMove(unsigned from,unsigned to,std::uint64_t id) {
        std::lock_guard lock(mutex_);
        auto& mounts=mounts_[static_cast<unsigned>(Family::Dimensions)];
        if (busy_ || from>=7 || to>=7 || from==to || !id ||
            mounts[from].id!=id || mounts[to].id || !FigureSize(Family::Dimensions,mounts[from].bytes.size())) return false;
        ++ticket_; busy_=true; move_from_=from;
        pending_slot_=std::pair{Family::Dimensions,to};
        request_=Request{ticket_,Family::Dimensions,to,{},id,from};
        return true;
    }
    std::optional<Request> Take() {
        std::lock_guard lock(mutex_);
        return std::exchange(request_,{});
    }
    void Finish(std::uint64_t ticket,Result result) {
        std::lock_guard lock(mutex_);
        if (busy_ && ticket==ticket_) {
            if (result==Result::Scanned || result==Result::Removed) {
                const auto [family,slot]=pending_slot_;
                if (move_from_<7 && family==Family::Dimensions) {
                    auto& mounts=mounts_[static_cast<unsigned>(family)];
                    reply_id_=mounts[move_from_].id;
                    mounts[slot]=std::exchange(mounts[move_from_],{});
                } else {
                    reply_id_=staged_.id;
                    mounts_[static_cast<unsigned>(family)][slot]=std::move(staged_);
                }
            } else if (staged_.id) {
                std::erase_if(saved_,[&](const SavedFigure& update) { return update.id==staged_.id; });
            }
            staged_={}; move_from_=MaxSlots;
            result_=result;
        }
    }
    bool Arm(const Request& request) {
        std::lock_guard lock(mutex_);
        if (!busy_ || request.ticket!=ticket_ || !request.id || request.tag.empty() ||
            pending_slot_!=std::pair{request.family,request.slot}) return false;
        staged_={request.ticket,request.id,0,request.tag};
        return true;
    }
    bool Commit(std::uint64_t ticket,Family family,unsigned slot,std::span<const std::uint8_t> bytes) {
        std::lock_guard lock(mutex_);
        if (static_cast<unsigned>(family)>=FamilyCount || slot>=Slots(family)) return false;
        auto& mount=mounts_[static_cast<unsigned>(family)][slot];
        auto* current=mount.ticket==ticket?&mount:
            staged_.ticket==ticket && pending_slot_==std::pair{family,slot}?&staged_:nullptr;
        // A moved LEGO tag keeps its original callback and write identity.
        if (!current && family==Family::Dimensions) {
            for (auto& candidate:mounts_[static_cast<unsigned>(family)])
                if (candidate.ticket==ticket && candidate.id) { current=&candidate; break; }
        }
        if (!current || !current->id || !SameFigure(family,current->bytes,bytes)) return false;
        if (!std::ranges::equal(current->bytes,bytes)) {
            const auto queued=std::ranges::find(saved_,current->id,&SavedFigure::id);
            if (queued==saved_.end() && saved_.size()>=32) return false;
            current->bytes.assign(bytes.begin(),bytes.end());
            SavedFigure update{current->id,++current->revision,current->bytes};
            if (queued==saved_.end()) saved_.push_back(std::move(update));
            else *queued=std::move(update);
        }
        return true;
    }
    struct Outgoing {
        std::deque<SavedFigure> before;
        std::optional<Result> reply;
        std::optional<SavedFigure> after;
    };
    Outgoing Drain() {
        std::lock_guard lock(mutex_);
        Outgoing out;
        auto it=saved_.begin();
        while (it!=saved_.end()) {
            if (busy_ && it->id==staged_.id) { ++it; continue; }
            if (it->id==reply_id_) out.after=std::move(*it);
            else out.before.push_back(std::move(*it));
            it=saved_.erase(it);
        }
        if (result_) { busy_=false; reply_id_=0; out.reply=std::exchange(result_,{}); }
        return out;
    }
    void Clear() {
        std::lock_guard lock(mutex_);
        request_.reset(); result_.reset(); busy_=false; mounts_={}; staged_={}; saved_.clear(); reply_id_=0; move_from_=MaxSlots;
    }
private:
    std::mutex mutex_;
    std::uint64_t ticket_{};
    bool busy_{};
    std::optional<Request> request_;
    std::optional<Result> result_;
    struct Mount {
        std::uint64_t ticket{},id{},revision{};
        std::vector<std::uint8_t> bytes;
    };
    std::pair<Family,unsigned> pending_slot_{};
    std::array<std::array<Mount,MaxSlots>,FamilyCount> mounts_{};
    Mount staged_;
    std::deque<SavedFigure> saved_;
    std::uint64_t reply_id_{};
    unsigned move_from_=MaxSlots;
};
inline Inbox HostInbox;
}
