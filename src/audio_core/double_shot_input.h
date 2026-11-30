// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "audio_core/input.h"

namespace AudioCore {
class DoubleShotInput final : public Input {
public:
    void StartSampling(const InputParameters& params) override;
    void StopSampling() override;
    bool IsSampling() override;
    void AdjustSampleRate(u32 sample_rate) override;
    Samples Read() override;

private:
    bool sampling{}, initialized{};
    u32 phase{};
    s16 current{}, next{};
};

bool VerifyDoubleShotMicrophone();
} // namespace AudioCore
