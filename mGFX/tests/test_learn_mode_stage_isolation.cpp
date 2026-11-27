#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureGpuAbi.h"
#include "epi/core/complex.hpp"
#include "epi/core/color.hpp"
#include "epi/mode/stage_mask_bits.hpp"
#include "epi/engine/epimorphism_flow.hpp"

#include <cmath>
#include <cstdio>
#include <vector>
#include <cassert>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[LearnModeStageIsolation] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;
    using namespace epi::mode_command::stage_mask;

    // -------------------------------------------------------------------------
    // Test 1: Canonical Stage Bitmask & Diagnostic Stage Encoding
    // -------------------------------------------------------------------------
    {
        int maskFull = make_stage_mask(0x3F, DiagnosticStage::FullPipeline);
        if (((maskFull >> 8) & 0x0F) != 0) return fail("DiagnosticStage::FullPipeline != 0");
        if ((maskFull & 0xFF) != 0x3F) return fail("Base bitmask != 0x3F");

        int maskT = make_stage_mask(0x3F, DiagnosticStage::Stage1_Transform);
        if (((maskT >> 8) & 0x0F) != 1) return fail("DiagnosticStage::Stage1_Transform != 1");

        int maskR = make_stage_mask(0x3F, DiagnosticStage::Stage2_Reduce);
        if (((maskR >> 8) & 0x0F) != 2) return fail("DiagnosticStage::Stage2_Reduce != 2");

        int maskSeed = make_stage_mask(0x3F, DiagnosticStage::Stage5_Seed);
        if (((maskSeed >> 8) & 0x0F) != 5) return fail("DiagnosticStage::Stage5_Seed != 5");

        std::printf("[LearnModeStageIsolation] Test 1 (Mask Encoding) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Canonical 2D Engine Stage Isolation (sample_once_learn)
    // -------------------------------------------------------------------------
    {
        auto transformFn = [](epi::Complexf z, float) {
            return epi::Complexf{z.re * 1.5f + 0.2f, z.im * 1.5f - 0.1f};
        };
        auto reduceFn = [](epi::Complexf z, float) {
            return epi::Complexf{std::clamp(z.re, -1.0f, 1.0f), std::clamp(z.im, -1.0f, 1.0f)};
        };
        auto sampleFn = [](epi::Complexf) {
            return epi::RGBAf{0.2f, 0.4f, 0.8f, 1.0f}; // Previous frame
        };
        auto colorFn = [](epi::RGBAf c, epi::Complexf, float) {
            return epi::RGBAf{c.r * 1.2f, c.g * 0.9f, c.b * 0.5f, c.a}; // Color transform
        };
        auto seedFn = [](epi::Complexf, float) {
            return epi::RGBAf{1.0f, 0.1f, 0.2f, 0.6f}; // Seed impulse
        };

        epi::Complexf z_sample{0.5f, -0.4f};
        epi::Complexf z_in{0.5f, -0.4f};

        // Stage 1 Isolation: Transform
        auto res1 = epi::flow::sample_once_learn(z_sample, z_in, 0.0f, make_stage_mask(0x3F, DiagnosticStage::Stage1_Transform),
                                                 transformFn, reduceFn, sampleFn, colorFn, seedFn);
        if (!std::isfinite(res1.stage_isolated_output.r) || res1.stage_isolated_output.a != 1.0f) {
            return fail("Stage 1 isolated output invalid");
        }

        // Stage 5 Isolation: Seed only
        auto res5 = epi::flow::sample_once_learn(z_sample, z_in, 0.0f, make_stage_mask(0x3F, DiagnosticStage::Stage5_Seed),
                                                 transformFn, reduceFn, sampleFn, colorFn, seedFn);
        if (res5.stage_isolated_output.r != 1.0f || res5.stage_isolated_output.g != 0.1f || res5.stage_isolated_output.b != 0.2f) {
            return fail("Stage 5 isolated output does not match raw seed impulse");
        }

        // Stage 6 Isolation: Full Blend
        auto res6 = epi::flow::sample_once_learn(z_sample, z_in, 0.0f, make_stage_mask(0x3F, DiagnosticStage::Stage6_Blend),
                                                 transformFn, reduceFn, sampleFn, colorFn, seedFn);
        if (std::abs(res6.stage_isolated_output.r - res6.blended_output.r) > 1e-6f) {
            return fail("Stage 6 isolated output != blended output");
        }

        // Bitmask Gating: Seed bit only (No Feedback)
        auto resSeedOnly = epi::flow::sample_once_learn(z_sample, z_in, 0.0f, Seed,
                                                        transformFn, reduceFn, sampleFn, colorFn, seedFn);
        if (resSeedOnly.stage_isolated_output.r != (1.0f * 0.6f)) { // 0.0*(1-0.6) + 1.0*0.6 = 0.6
            return fail("Seed-only bitmask gating failed");
        }

        std::printf("[LearnModeStageIsolation] Test 2 (2D Canonical Flow Isolation) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: 3D Sculpture Oracle Learn Mode Stage Isolation
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams baseParams{};
        baseParams.inner = InnerMap::Sinh;
        baseParams.reduction = ReductionMode::Torus;
        baseParams.seedType = SeedType::Border;
        baseParams.colorEffect = ColorEffectType::StandardHSV;
        baseParams.feedbackIterations = 3;

        // Stage 1 (Transform Isolation): Check coordinates
        SculptureProgramParams pStage1 = baseParams;
        pStage1.stageMask = (1U << 8) | 0x3FU;
        SculptureProgram prog1(pStage1);
        auto snap1 = std::make_unique<SculptureSnapshot>();
        prog1.evaluate(0.0f, 0.0f, *snap1);
        for (std::size_t i = 0; i < 100; ++i) {
            if (!std::isfinite(snap1->samples[i].x) || !std::isfinite(snap1->samples[i].y) || !std::isfinite(snap1->samples[i].z)) {
                return fail("3D Stage 1 evaluation contains NaN/Inf");
            }
        }

        // Stage 4 (Material Coordinate Grayscale Isolation)
        SculptureProgramParams pStage4 = baseParams;
        pStage4.stageMask = (4U << 8) | 0x3FU;
        SculptureProgram prog4(pStage4);
        auto snap4 = std::make_unique<SculptureSnapshot>();
        prog4.evaluate(0.5f, 0.0f, *snap4);
        for (std::size_t i = 0; i < 100; ++i) {
            const auto& s = snap4->samples[i];
            if (s.r != s.g || s.g != s.b) {
                return fail("3D Stage 4 did not emit neutral grayscale (r == g == b)");
            }
            if (s.r < 0.0f || s.r > 1.0f) {
                return fail("3D Stage 4 materialCoordinate out of [0, 1]");
            }
        }

        // Stage 5 (Orbital Energy Grayscale Isolation)
        SculptureProgramParams pStage5 = baseParams;
        pStage5.stageMask = (5U << 8) | 0x3FU;
        SculptureProgram prog5(pStage5);
        auto snap5 = std::make_unique<SculptureSnapshot>();
        prog5.evaluate(0.5f, 0.0f, *snap5);
        for (std::size_t i = 0; i < 100; ++i) {
            const auto& s = snap5->samples[i];
            if (s.r != s.g || s.g != s.b) {
                return fail("3D Stage 5 did not emit neutral grayscale for orbit energy");
            }
        }

        // Stage 6 (Orbit Trap Proximity Grayscale Isolation)
        SculptureProgramParams pStage6 = baseParams;
        pStage6.stageMask = (6U << 8) | 0x3FU;
        SculptureProgram prog6(pStage6);
        auto snap6 = std::make_unique<SculptureSnapshot>();
        prog6.evaluate(0.5f, 0.0f, *snap6);
        for (std::size_t i = 0; i < 100; ++i) {
            const auto& s = snap6->samples[i];
            if (s.r != s.g || s.g != s.b) {
                return fail("3D Stage 6 did not emit neutral grayscale for trap density");
            }
        }

        // Full Reset Mode: 0x8000003F
        SculptureProgramParams pReset = baseParams;
        pReset.stageMask = 0x8000003FU;
        SculptureProgram progReset(pReset);
        auto snapReset = std::make_unique<SculptureSnapshot>();
        progReset.evaluate(0.5f, 0.0f, *snapReset);
        bool colorVariation = false;
        for (std::size_t i = 0; i < 100; ++i) {
            if (snapReset->samples[i].r != snapReset->samples[i].g) {
                colorVariation = true;
                break;
            }
        }
        if (!colorVariation) {
            return fail("Full reset pipeline did not produce multi-channel color variations");
        }

        std::printf("[LearnModeStageIsolation] Test 3 (3D Sculpture Oracle Learn Mode Isolation) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Individual Stage Bitmask Gating (Transform, Reduce, Seed, Blend, Color)
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams baseParams{};
        baseParams.inner = InnerMap::Sinh;
        baseParams.reduction = ReductionMode::Torus;
        baseParams.seedType = SeedType::Border;
        baseParams.colorEffect = ColorEffectType::DistanceHSV;
        baseParams.feedbackIterations = 3;

        // 4.1: No Transform (Identity Passthrough)
        SculptureProgramParams pNoTransform = baseParams;
        pNoTransform.stageMask = 0x3FU & ~learn_mode::bit(learn_mode::Stage::Transform);
        SculptureProgram progNoT(pNoTransform);
        auto snapNoT = std::make_unique<SculptureSnapshot>();
        progNoT.evaluate(0.5f, 0.0f, *snapNoT);
        for (std::size_t i = 0; i < 100; ++i) {
            if (!std::isfinite(snapNoT->samples[i].x)) return fail("No-Transform evaluation failed");
        }

        // 4.2: No Reduce (Unfolded Domain)
        SculptureProgramParams pNoReduce = baseParams;
        pNoReduce.stageMask = 0x3FU & ~learn_mode::bit(learn_mode::Stage::Reduce);
        SculptureProgram progNoR(pNoReduce);
        auto snapNoR = std::make_unique<SculptureSnapshot>();
        progNoR.evaluate(0.5f, 0.0f, *snapNoR);
        for (std::size_t i = 0; i < 100; ++i) {
            if (!std::isfinite(snapNoR->samples[i].x)) return fail("No-Reduce evaluation failed");
        }

        // 4.3: No Seed (Zero Seed Injection)
        SculptureProgramParams pNoSeed = baseParams;
        pNoSeed.stageMask = 0x3FU & ~learn_mode::bit(learn_mode::Stage::Seed);
        SculptureProgram progNoS(pNoSeed);
        auto snapNoS = std::make_unique<SculptureSnapshot>();
        progNoS.evaluate(0.5f, 0.0f, *snapNoS);
        for (std::size_t i = 0; i < 100; ++i) {
            if (snapNoS->samples[i].nw != 0.0f) {
                return fail("No-Seed bitmask did not produce zero seed weight (nw == 0.0)");
            }
        }

        // 4.4: No Color (Zero Material Coordinate)
        SculptureProgramParams pNoColor = baseParams;
        pNoColor.stageMask = 0x3FU & ~learn_mode::bit(learn_mode::Stage::Color);
        SculptureProgram progNoC(pNoColor);
        auto snapNoC = std::make_unique<SculptureSnapshot>();
        progNoC.evaluate(0.5f, 0.0f, *snapNoC);
        for (std::size_t i = 0; i < 100; ++i) {
            if (snapNoC->samples[i].a != 0.0f) {
                return fail("No-Color bitmask did not produce zero material alpha (a == 0.0)");
            }
            if (snapNoC->samples[i].r != 0.0f) {
                return fail("No-Color bitmask did not bypass palette evaluation (r == 0.0)");
            }
        }

        // 4.5: No Blend (Unblended Reduced Domain)
        SculptureProgramParams pNoBlend = baseParams;
        pNoBlend.stageMask = 0x3FU & ~learn_mode::bit(learn_mode::Stage::Blend);
        SculptureProgram progNoB(pNoBlend);
        auto snapNoB = std::make_unique<SculptureSnapshot>();
        progNoB.evaluate(0.5f, 0.0f, *snapNoB);
        for (std::size_t i = 0; i < 100; ++i) {
            if (!std::isfinite(snapNoB->samples[i].x)) return fail("No-Blend evaluation failed");
        }

        std::printf("[LearnModeStageIsolation] Test 4 (Individual Stage Bitmask Gating) PASSED\n");
    }

    std::printf("[LearnModeStageIsolation] ALL TESTS PASSED SUCCESSFULLY!\n");
    return 0;
}
