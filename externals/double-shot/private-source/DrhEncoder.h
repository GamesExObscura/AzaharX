// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "DrhRecord.h"
#include <memory>

namespace gamepad {
// Private single-owner encoder. No CemuX linkage or transport. A preferred
// reference that does not match the actual codec state forces a real IDR.
class DrhEncoder {
public:
    explicit DrhEncoder(unsigned quantizer=32);
    ~DrhEncoder();
    struct Result { drh_record::Record record; std::uint64_t reference; };
    Result Encode(std::span<const std::uint8_t> i420,std::uint64_t picture,std::uint64_t preferred_reference);
    void WriteReconstruction(std::ostream&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
