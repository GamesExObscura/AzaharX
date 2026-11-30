// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>

namespace gamepad {
// Private preview sink. The optional LAN path does not use physical firmware.
class LiveDrcPreview {
public:
    explicit LiveDrcPreview(unsigned frame_limit, bool game_audio=false, bool bidirectional=false,
                            bool fault_recovery=false, const std::filesystem::path& lan={});
    ~LiveDrcPreview();
    bool Submit(std::span<const std::uint8_t> i420, std::uint64_t capture_us);
    static void SubmitGamePadAudio(std::span<const std::int16_t> stereo48k) noexcept;
    unsigned Received() const noexcept;
    bool Done() const noexcept;
    // Joins only after the session stops. Writes receiver-side evidence, never input.
    void Save(const std::filesystem::path& dir);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
