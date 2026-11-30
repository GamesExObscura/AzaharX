// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.

#include <catch2/catch_test_macros.hpp>
#include <fmt/core.h>
#include <cstdlib>

#include "audio_core/hle/decoder.h"
#include "audio_core/hle/hle.h"
#include "audio_core/lle/lle.h"
#include "common/common_paths.h"
#include "common/file_util.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/memory.h"

TEST_CASE("DSP firmware sleep protocol reference", "[audio_core][lle][sleep-reference]") {
    const auto path = std::getenv("DOUBLE_SHOT_DSP_REFERENCE");
    if (!path) {
        SKIP("Requires the user's DSP component, kept outside the distributable");
    }
    Core::System system;
    Memory::MemorySystem memory{system};
    Core::Timing timing(1, 100);
    Kernel::KernelSystem kernel(memory, timing, [] {}, Kernel::MemoryMode::NewProd, 1);
    AudioCore::DspLle dsp(system, memory, timing, true);
    FileUtil::IOFile file(path, "rb");
    REQUIRE(file.IsOpen());
    std::vector<u8> firmware(file.GetSize());
    REQUIRE(file.ReadBytes(firmware.data(), firmware.size()) == firmware.size());
    unsigned interrupts = 0;
    dsp.SetInterruptHandler([&](Service::DSP::InterruptType, AudioCore::DspPipe) {
        ++interrupts;
    });
    dsp.LoadComponent(firmware);
    auto advance = [&] {
        timing.GetTimer(0)->AddTicks(timing.GetTimer(0)->GetDowncount());
        timing.GetTimer(0)->Advance();
        timing.GetTimer(0)->SetNextSlice();
    };
    std::array<u8, 4> command{};
    dsp.PipeWrite(AudioCore::DspPipe::Audio, command);
    dsp.SetSemaphore(0x4000);
    for (unsigned i = 0; i < 20000 && dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio) < 32; ++i) {
        advance();
    }
    REQUIRE(dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio) >= 32);
    const auto variables = dsp.PipeRead(AudioCore::DspPipe::Audio,
                                      dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio));
    const auto counter_address = static_cast<u16>(variables[2] | variables[3] << 8);
    auto counter = memory.GetDspMemory(0x40000 + counter_address * 2);
    counter[0] = 4;
    counter[1] = 0;
    dsp.SetSemaphore(0x4000);
    for (unsigned i = 0; i < 100; ++i) {
        advance();
    }
    const auto before = interrupts;
    const auto start = timing.GetGlobalTimeUs();
    command[0] = 3;
    dsp.PipeWrite(AudioCore::DspPipe::Audio, command);
    bool acknowledged = false;
    for (unsigned i = 0; i < 20000; ++i) {
        if (dsp.RecvDataIsReady(0) && dsp.RecvData(0) == 1) {
            acknowledged = true;
            break;
        }
        advance();
    }
    fmt::print("Firmware sleep: ack={}us, interrupts={}, pipe_bytes={}\n",
               (timing.GetGlobalTimeUs() - start).count(), interrupts - before,
               dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio));
    REQUIRE(acknowledged);
    CHECK(dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio) == 0);
}

TEST_CASE("DSP sleep does not publish initialization data", "[audio_core][hle][sleep]") {
    Core::System system;
    Memory::MemorySystem memory{system};
    Core::Timing timing(1, 100);
    AudioCore::DspHle dsp(system, memory, timing);
    unsigned interrupts = 0;
    dsp.SetInterruptHandler([&](Service::DSP::InterruptType, AudioCore::DspPipe) {
        ++interrupts;
    });

    std::array<u8, 4> command{};
    dsp.PipeWrite(AudioCore::DspPipe::Audio, command);
    const auto addresses = dsp.PipeRead(AudioCore::DspPipe::Audio, 32);
    REQUIRE(addresses.size() == 32);
    REQUIRE(interrupts == 1);

    for (unsigned cycle = 0; cycle < 8; ++cycle) {
        const auto before_sleep = interrupts;
        command[0] = 3;
        dsp.PipeWrite(AudioCore::DspPipe::Audio, command);
        CHECK_FALSE(dsp.RecvDataIsReady(0));
        CHECK(dsp.RecvData(0) == 0);
        CHECK(dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio) == 0);
        CHECK(interrupts == before_sleep + 1);
        for (unsigned i = 0; i < 20000 && !dsp.RecvDataIsReady(0); ++i) {
            timing.GetTimer(0)->AddTicks(timing.GetTimer(0)->GetDowncount());
            timing.GetTimer(0)->Advance();
            timing.GetTimer(0)->SetNextSlice();
        }
        CHECK(dsp.RecvDataIsReady(0));
        CHECK(dsp.RecvData(0) == 1);
        CHECK(dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio) == 0);
        CHECK(interrupts == before_sleep + 1);

        command[0] = 2;
        dsp.PipeWrite(AudioCore::DspPipe::Audio, command);
        CHECK(dsp.RecvData(0) == 0);
        CHECK(interrupts == before_sleep + 2);
        CHECK(dsp.PipeRead(AudioCore::DspPipe::Audio, 32) == addresses);
    }

    const auto before_shutdown = interrupts;
    command[0] = 1;
    dsp.PipeWrite(AudioCore::DspPipe::Audio, command);
    CHECK(dsp.RecvData(0) == 1);
    CHECK(dsp.GetPipeReadableSize(AudioCore::DspPipe::Audio) == 0);
    CHECK(interrupts == before_shutdown);
}

TEST_CASE("DSP LLE vs HLE", "[audio_core][hle]") {
    Core::System system;
    Memory::MemorySystem hle_memory{system};
    Core::Timing hle_core_timing(1, 100);

    Memory::MemorySystem lle_memory{system};
    Core::Timing lle_core_timing(1, 100);
    Kernel::KernelSystem lle_kernel(
        lle_memory, lle_core_timing, [] {}, Kernel::MemoryMode::NewProd, 1);

    AudioCore::DspHle hle(system, hle_memory, hle_core_timing);
    AudioCore::DspLle lle(system, lle_memory, lle_core_timing, true);

    // Initialise LLE
    {
        FileUtil::SetUserPath();
        // see tests/audio_core/lle/lle.cpp for details on dspaudio.cdc
        std::string firm_filepath =
            FileUtil::GetUserPath(FileUtil::UserPath::SDMCDir) + "3ds" DIR_SEP "dspaudio.cdc";

        if (!FileUtil::Exists(firm_filepath)) {
            SKIP("Test requires dspaudio.cdc");
        }

        FileUtil::IOFile firm_file(firm_filepath, "rb");

        std::vector<u8> firm_file_buf(firm_file.GetSize());
        firm_file.ReadArray(firm_file_buf.data(), firm_file_buf.size());
        lle.LoadComponent(firm_file_buf);
        lle.SetInterruptHandler([](Service::DSP::InterruptType type, AudioCore::DspPipe pipe) {
            fmt::print("LLE SetInterruptHandler type={} pipe={}\n", type, pipe);
        });
    }
    // Initialise HLE
    {
        hle.SetInterruptHandler([](Service::DSP::InterruptType type, AudioCore::DspPipe pipe) {
            fmt::print("HLE SetInterruptHandler type={} pipe={}\n", type, pipe);
        });
    }

    SECTION("Initialise Audio Pipe") {
        std::vector<u8> buffer(4, 0);
        buffer[0] = 0;

        // LLE
        {
            lle.PipeWrite(AudioCore::DspPipe::Audio, buffer);
            lle.SetSemaphore(0x4000);

            // todo: wait for interrupt
            do {
                lle_core_timing.GetTimer(0)->AddTicks(lle_core_timing.GetTimer(0)->GetDowncount());
                lle_core_timing.GetTimer(0)->Advance();
                lle_core_timing.GetTimer(0)->SetNextSlice();
            } while (lle.GetPipeReadableSize(AudioCore::DspPipe::Audio) == 0);

            REQUIRE(lle.GetPipeReadableSize(AudioCore::DspPipe::Audio) >= 32);
        }
        std::vector<u8> lle_read_buffer;
        lle_read_buffer = lle.PipeRead(AudioCore::DspPipe::Audio, 2);
        u16 lle_size;
        std::memcpy(&lle_size, lle_read_buffer.data(), sizeof(lle_size));
        lle_read_buffer = lle.PipeRead(AudioCore::DspPipe::Audio, lle_size * 2);

        // HLE
        {
            hle.PipeWrite(AudioCore::DspPipe::Audio, buffer);
            REQUIRE(hle.GetPipeReadableSize(AudioCore::DspPipe::Audio) >= 32);
        }
        std::vector<u8> hle_read_buffer(32);
        hle_read_buffer = hle.PipeRead(AudioCore::DspPipe::Audio, 2);
        u16 hle_size;
        std::memcpy(&hle_size, hle_read_buffer.data(), sizeof(hle_size));
        hle_read_buffer = hle.PipeRead(AudioCore::DspPipe::Audio, hle_size * 2);

        REQUIRE(hle_size == lle_size);
        REQUIRE(hle_read_buffer == lle_read_buffer);
    }

    SECTION("Initialise Binary Pipe") {
        std::vector<u8> buffer(32, 0);
        AudioCore::HLE::BinaryMessage& request =
            *reinterpret_cast<AudioCore::HLE::BinaryMessage*>(buffer.data());

        request.header.codec = AudioCore::HLE::DecoderCodec::DecodeAAC;
        request.header.cmd = AudioCore::HLE::DecoderCommand::Init;

        // Values used by Pokemon X
        request.header.result = static_cast<AudioCore::HLE::ResultStatus>(3);
        request.decode_aac_init.unknown1 = 1;
        request.decode_aac_init.unknown2 = 0xFFFF'FFFF;
        request.decode_aac_init.unknown3 = 1;
        request.decode_aac_init.unknown4 = 0;
        request.decode_aac_init.unknown5 = 1;
        request.decode_aac_init.unknown6 = 0x20;

        // LLE
        lle.PipeWrite(AudioCore::DspPipe::Binary, buffer);
        lle.SetSemaphore(0x4000);

        // todo: wait for interrupt
        do {
            lle_core_timing.GetTimer(0)->AddTicks(lle_core_timing.GetTimer(0)->GetDowncount());
            lle_core_timing.GetTimer(0)->Advance();
            lle_core_timing.GetTimer(0)->SetNextSlice();
        } while (lle.GetPipeReadableSize(AudioCore::DspPipe::Binary) == 0);

        REQUIRE(lle.GetPipeReadableSize(AudioCore::DspPipe::Binary) >= 32);

        std::vector<u8> lle_read_buffer = lle.PipeRead(AudioCore::DspPipe::Binary, 32);
        AudioCore::HLE::BinaryMessage& resp =
            *reinterpret_cast<AudioCore::HLE::BinaryMessage*>(lle_read_buffer.data());
        CHECK(resp.header.result == AudioCore::HLE::ResultStatus::Success);

        // HLE
        {
            hle.PipeWrite(AudioCore::DspPipe::Binary, buffer);
            REQUIRE(hle.GetPipeReadableSize(AudioCore::DspPipe::Binary) >= 32);
        }
        std::vector<u8> hle_read_buffer = hle.PipeRead(AudioCore::DspPipe::Binary, 32);

        REQUIRE(hle_read_buffer == lle_read_buffer);
    }
}
