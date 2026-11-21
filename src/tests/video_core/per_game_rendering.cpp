// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.

#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <catch2/catch_test_macros.hpp>
#include <fmt/format.h>
#include "common/hacks/hack_manager.h"
#include "video_core/pica/command_logging.h"
#include "video_core/pica/regs_internal.h"
#include "video_core/pica/shader_setup.h"
#include "video_core/shader/generator/glsl_shader_decompiler.h"
#include "video_core/shader/generator/shader_gen.h"

using namespace Pica::Shader::Generator;

TEST_CASE("Vertex boolean specialization is limited to validated titles", "[per_game_rendering]") {
    REQUIRE(ShouldSpecializeVertexBools(0x000400000007C700ULL)); // Mario Tennis Open USA
    REQUIRE(ShouldSpecializeVertexBools(0x0004000000055F00ULL)); // Dark Moon USA
    for (const u64 title :
         {0ULL, 0x00040000000DCD00ULL, 0x0004000000030800ULL, 0x0004000000055E00ULL}) {
        REQUIRE_FALSE(ShouldSpecializeVertexBools(title));
    }
}

TEST_CASE("Golf intro fixes stay scoped to Golf", "[per_game_rendering]") {
    using namespace Common::Hacks;
    constexpr u64 golf = 0x00040000000DCD00ULL;
    REQUIRE(hack_manager.GetHackAllowMode(HackType::RIGHT_EYE_DISABLE, golf) ==
            HackAllowMode::DISALLOW);
    REQUIRE(hack_manager.OverrideBooleanSetting(HackType::FORCE_PRESENT_EVERY_FRAME, golf, false));
    REQUIRE(hack_manager.OverrideBooleanSetting(HackType::LIMIT_INVALID_PICA_LOGGING, golf, false));
    for (const u64 title :
         {0ULL, 0x000400000007C700ULL, 0x0004000000055F00ULL, 0x00040000000DCE00ULL}) {
        REQUIRE_FALSE(hack_manager.OverrideBooleanSetting(HackType::LIMIT_INVALID_PICA_LOGGING,
                                                          title, false));
        REQUIRE_FALSE(
            hack_manager.OverrideBooleanSetting(HackType::FORCE_PRESENT_EVERY_FRAME, title, false));
    }
}

TEST_CASE("Specialized vertex keys preserve mode and boolean state through serialization",
          "[per_game_rendering]") {
    auto setup = std::make_unique<Pica::ShaderSetup>();
    Pica::RegsInternal regs{};
    regs.vs.bool_uniforms.Assign(0);
    const PicaVSConfig dynamic0{regs, *setup, false};
    const PicaVSConfig specialized0{regs, *setup, true};
    regs.vs.bool_uniforms.Assign(0xFFFF);
    const PicaVSConfig dynamic1{regs, *setup, false};
    const PicaVSConfig specialized1{regs, *setup, true};
    REQUIRE(dynamic0.Hash() == dynamic1.Hash());
    REQUIRE(specialized0.Hash() != specialized1.Hash());
    REQUIRE(dynamic0.Hash() != specialized0.Hash());
    std::array<u8, sizeof(PicaVSConfig)> bytes{};
    std::memcpy(bytes.data(), &specialized1, bytes.size());
    PicaVSConfig restored;
    std::memcpy(&restored, bytes.data(), bytes.size());
    REQUIRE(restored.Hash() == specialized1.Hash());
    REQUIRE(restored.state.bool_uniforms == 0xFFFF);
    REQUIRE(restored.state.specialize_bool_uniforms == 1);
}

TEST_CASE("Boolean shader branches preserve polarity and all other generated source",
          "[per_game_rendering]") {
    auto code = std::make_unique<Pica::ProgramCode>();
    auto swizzle = std::make_unique<Pica::SwizzleData>();
    const GLSL::RegGetter reg = [](u32 i) { return fmt::format("r{}", i); };
    for (u32 bit = 0; bit < 16; ++bit) {
        for (u32 opcode : {0x26U, 0x27U, 0x2DU}) { // CALLU, IFU, JMPU
            for (u32 invert = 0; invert < (opcode == 0x2D ? 2U : 1U); ++invert) {
                code->fill(0x21U << 26); // NOP
                (*code)[0] =
                    (opcode << 26) | (bit << 22) | (2U << 10) | (opcode == 0x2D ? invert : 1U);
                (*code)[3] = 0x22U << 26; // END
                for (const bool sanitize : {false, true}) {
                    const auto dynamic =
                        GLSL::DecompileProgram(*code, *swizzle, 0, reg, reg, sanitize, false, 0);
                    REQUIRE_FALSE(dynamic.empty());
                    const auto condition =
                        fmt::format("(uniforms.b & {}u) {} 0u", 1U << bit, invert ? "==" : "!=");
                    const auto position = dynamic.find(condition);
                    REQUIRE(position != std::string::npos);
                    for (const bool set : {false, true}) {
                        const u16 bools = set ? static_cast<u16>(1U << bit) : 0;
                        auto expected = dynamic;
                        expected.replace(position, condition.size(),
                                         set != static_cast<bool>(invert) ? "true" : "false");
                        const auto specialized = GLSL::DecompileProgram(*code, *swizzle, 0, reg,
                                                                        reg, sanitize, true, bools);
                        REQUIRE(specialized == expected);
                        REQUIRE(GLSL::DecompileProgram(*code, *swizzle, 0, reg, reg, sanitize,
                                                       false, bools) == dynamic);
                    }
                }
            }
        }
    }
}

TEST_CASE("Invalid-register diagnostics retain samples without a logging flood",
          "[per_game_rendering]") {
    REQUIRE_FALSE(Pica::ShouldReportInvalidRegisterWrite(0));
    u64 reports = 0;
    for (u64 count = 1; count <= 404000; ++count) {
        reports += Pica::ShouldReportInvalidRegisterWrite(count);
    }
    REQUIRE(reports == 20);
    REQUIRE(Pica::ShouldReportInvalidRegisterWrite(262144));
    REQUIRE_FALSE(Pica::ShouldReportInvalidRegisterWrite(404000));
}
