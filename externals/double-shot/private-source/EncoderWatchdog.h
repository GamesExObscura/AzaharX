// SPDX-License-Identifier: MIT
#pragma once
#include <atomic>
#include <cstdint>

namespace doubleshot::device {
/* A completion or new frame may race a watchdog observation. Claim only the
 * exact still-active timestamp; a later timestamp must never underflow. */
inline bool ClaimEncoderTimeout(std::atomic_uint64_t& busy, std::uint64_t observed,
                                std::uint64_t now, std::uint64_t limit=3'000'000)
{
    if (!observed || now<observed || now-observed<=limit)
        return false;
    return busy.compare_exchange_strong(observed, 0, std::memory_order_acq_rel,
                                        std::memory_order_acquire);
}
}
