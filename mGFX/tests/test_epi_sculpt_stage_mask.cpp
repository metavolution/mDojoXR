#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculptureGpuAbi.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include "../3dEpiSculpTMorph/SculptureLearnMode.h"
#include "../3dEpiSculpTMorph/SculpturePipelineCoordinator.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestEpiSculptStageMask] Starting 6-Stage Learn Mode & Diagnostic Decomposition checks...\n";

    // Test 1: Full Pipeline Default Invariant (0x3F)
    {
        SculptureProgramParams params{};
        params.stageMask = 0x3FU;
        SculptureProgram prog(params);
        SculptureSnapshot snap = prog.evaluate(1.0f, 0.0f);

        std::size_t activeCount = 0;
        for (std::size_t i = 0; i < snap.samples.size(); ++i) {
            const auto& s = snap.samples[i];
            assert(std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z));
            assert(std::isfinite(s.radius) && s.radius > 0.0f);
            assert(std::isfinite(s.r) && s.r >= 0.0f && s.r <= 1.0f);
            if (s.radius > 0.1f) activeCount++;
        }
        std::cout << "  Default Pipeline Active Samples: " << activeCount << " / " << snap.samples.size() << "\n";
        assert(activeCount > 100 && "Full pipeline must produce active samples");
    }

    // Test 2: Color Stage Bypass (Stage 4, Bit 3, Mask 0x37)
    {
        SculptureProgramParams params{};
        params.stageMask = 0x37U; // Bit 3 cleared (Color stage disabled)
        SculptureProgram prog(params);
        SculptureSnapshot snap = prog.evaluate(1.0f, 0.0f);

        for (std::size_t i = 0; i < 500; ++i) {
            assert(snap.samples[i].r == 0.0f && "Disabling Color stage must set material coordinate (s.r) to 0.0f");
        }
        std::cout << "  Color Stage Bypass validated: all material coordinates zeroed.\n";
    }

    // Test 3: Seed Window Stage Bypass (Stage 5, Bit 4, Mask 0x2F)
    {
        SculptureProgramParams params{};
        params.stageMask = 0x2FU; // Bit 4 cleared (Seed stage disabled)
        SculptureProgram prog(params);
        SculptureSnapshot snap = prog.evaluate(1.0f, 0.0f);

        for (std::size_t i = 0; i < 500; ++i) {
            assert(snap.samples[i].nw == 0.0f && "Disabling Seed stage must set final seed weight (s.nw) to 0.0f");
        }
        std::cout << "  Seed Stage Bypass validated: seed window density zeroed.\n";
    }

    // Test 4: Diagnostic Inspection Stages (evalStage = 1 to 6)
    {
        for (std::uint32_t evalStage = 1; evalStage <= 6; ++evalStage) {
            SculptureProgramParams params{};
            params.stageMask = 0x3FU | (evalStage << 8);
            SculptureProgram prog(params);
            SculptureSnapshot snap = prog.evaluate(1.0f, 0.0f);

            for (std::size_t i = 0; i < 100; ++i) {
                const auto& s = snap.samples[i];
                assert(std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z));
                assert(std::isfinite(s.r) && std::isfinite(s.g) && std::isfinite(s.b));
                if (evalStage >= 4) {
                    // Stages 4-6 produce grayscale diagnostic scalar outputs (r == g == b)
                    assert(std::abs(s.r - s.g) < 1e-4f && "Diagnostic grayscale output must match across r and g");
                    assert(std::abs(s.g - s.b) < 1e-4f && "Diagnostic grayscale output must match across g and b");
                }
            }
            std::cout << "  Diagnostic evalStage " << evalStage << " evaluated cleanly.\n";
        }
    }

    // Test 5: GPU ABI Packing of stageMask
    {
        SculptureProgramParams params{};
        params.stageMask = 0x053EU; // stageMask with evalStage=5, bits 1,2,3,4,5 set
        gpu_abi::SculptureProgramParamsGpu gpuParams = gpu_abi::packProgramParams(params);
        assert(gpuParams.stageMask == 0x053EU && "GPU ABI must preserve stageMask faithfully");
        std::cout << "  GPU ABI stageMask packing validated.\n";
    }

    // Test 6: Solo and Accumulative Stage Masks
    {
        assert(learn_mode::maskForSoloStage(learn_mode::Stage::Transform) == 0x01U);
        assert(learn_mode::maskForSoloStage(learn_mode::Stage::Reduce) == 0x02U);
        assert(learn_mode::maskForSoloStage(learn_mode::Stage::FeedbackSample) == 0x04U);
        assert(learn_mode::maskForSoloStage(learn_mode::Stage::Color) == 0x08U);
        assert(learn_mode::maskForSoloStage(learn_mode::Stage::Seed) == 0x10U);
        assert(learn_mode::maskForSoloStage(learn_mode::Stage::Blend) == 0x20U);

        assert(learn_mode::maskForAccumulativeStage(learn_mode::Stage::Transform) == 0x01U);
        assert(learn_mode::maskForAccumulativeStage(learn_mode::Stage::Reduce) == 0x03U);
        assert(learn_mode::maskForAccumulativeStage(learn_mode::Stage::FeedbackSample) == 0x07U);
        assert(learn_mode::maskForAccumulativeStage(learn_mode::Stage::Color) == 0x0FU);
        assert(learn_mode::maskForAccumulativeStage(learn_mode::Stage::Seed) == 0x1FU);
        assert(learn_mode::maskForAccumulativeStage(learn_mode::Stage::Blend) == 0x3FU);
        std::cout << "  Solo and Accumulative bitmasks verified.\n";
    }

    // Test 7: Mathematical Formulas, Descriptions & Pedagogical Report
    {
        for (std::uint8_t s = 0; s < 6; ++s) {
            const auto stage = static_cast<learn_mode::Stage>(s);
            assert(!learn_mode::stageName(stage).empty());
            assert(!learn_mode::stageMathematicalFormula(stage).empty());
            assert(!learn_mode::stageEducationalExplanation(stage).empty());
        }

        const std::string report = learn_mode::formatFullPedagogicalReport(0x3FU);
        assert(!report.empty() && report.find("EPIMORPHIC 3D MATHEMATICAL PIPELINE") != std::string::npos);
        assert(report.find("ACTIVE") != std::string::npos);
        std::cout << "  Educational formulas, explanations, and pedagogical report verified.\n";
    }

    // Test 8: SculpturePipelineCoordinator Pedagogical Integration
    {
        SculpturePipelineCoordinator coordinator;
        coordinator.setLearnStageSolo(learn_mode::Stage::Transform);
        assert(coordinator.telemetry().activeStageMask == 0x01U);

        coordinator.setLearnStageAccumulative(learn_mode::Stage::Reduce);
        assert(coordinator.telemetry().activeStageMask == 0x03U);

        const std::string coordReport = coordinator.getLearnModePedagogicalReport();
        assert(!coordReport.empty());
        assert(coordReport.find("Stage 1: Transform") != std::string::npos);

        coordinator.resetLearnModeStages();
        assert(coordinator.telemetry().activeStageMask == 0x3FU);
        std::cout << "  SculpturePipelineCoordinator educational control integration verified.\n";
    }

    std::cout << "[TestEpiSculptStageMask] All 8 Learn Mode & Diagnostic checks passed successfully!\n";
    return 0;
}
