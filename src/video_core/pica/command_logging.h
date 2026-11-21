// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.

#pragma once

#include <bit>
#include "common/common_types.h"

namespace Pica {

// Retain initial examples and exponentially spaced totals without flooding
// the logging queue when the guest repeatedly submits invalid register IDs.
constexpr bool ShouldReportInvalidRegisterWrite(u64 count) {
    return count != 0 && (count <= 4 || std::has_single_bit(count));
}

} // namespace Pica
