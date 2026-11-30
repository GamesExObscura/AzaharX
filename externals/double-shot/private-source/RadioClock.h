// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
#include <optional>

namespace gamepad {
struct RadioTime {
    std::uint32_t low_microseconds, uncertainty_us, radio_epoch;
};
// Maps steady-clock probes to radio TSF; never substitutes wall time for missing TSF.
class RadioClock {
public:
    static constexpr std::uint64_t MaxRoundTripUs = 4000, MaxAgeUs = 500000;
    void Reset(); // Required on USB/session loss, not only a radio-epoch change.
    bool Observe(std::uint64_t host_send_us, std::uint64_t host_receive_us,
                 std::uint32_t tsf_low, std::uint32_t radio_epoch);
    std::optional<RadioTime> At(std::uint64_t steady_now_us) const;
private:
    std::uint64_t midpoint_ = 0, half_rtt_ = 0;
    std::uint32_t low_ = 0, epoch_ = 0, blocked_epoch_ = 0;
    bool candidate_ = false, ready_ = false;
};
}
