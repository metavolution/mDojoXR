#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureGpuAbi.h"
#include "SculptureEventBus.h"
#include "epi/engine/variable_rate_stage.hpp"

#include <cmath>
#include <cstdio>
#include <vector>
#include <cassert>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[VariableRateStageEngine] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;
    using namespace epi::engine;

    // -------------------------------------------------------------------------
    // Test 1: Resolution Tier Scaling & Dimensions
    // -------------------------------------------------------------------------
    {
        if (get_tier_scale(StageResolutionTier::Full) != 1.0f) return fail("Full tier scale != 1.0");
        if (get_tier_scale(StageResolutionTier::Half) != 0.5f) return fail("Half tier scale != 0.5");
        if (get_tier_scale(StageResolutionTier::Quarter) != 0.25f) return fail("Quarter tier scale != 0.25");

        auto [wFull, hFull] = get_tier_dimensions(3840, 2160, StageResolutionTier::Full);
        if (wFull != 3840 || hFull != 2160) return fail("Full dimensions mismatch");

        auto [wHalf, hHalf] = get_tier_dimensions(3840, 2160, StageResolutionTier::Half);
        if (wHalf != 1920 || hHalf != 1080) return fail("Half dimensions mismatch");

        auto [wQuarter, hQuarter] = get_tier_dimensions(3840, 2160, StageResolutionTier::Quarter);
        if (wQuarter != 960 || hQuarter != 540) return fail("Quarter dimensions mismatch");

        if (get_tier_voxel_dimension(64, StageResolutionTier::Full) != 64) return fail("Full voxel dim != 64");
        if (get_tier_voxel_dimension(64, StageResolutionTier::Half) != 32) return fail("Half voxel dim != 32");
        if (get_tier_voxel_dimension(64, StageResolutionTier::Quarter) != 16) return fail("Quarter voxel dim != 16");

        std::printf("[VariableRateStageEngine] Test 1 (Tier Scaling) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Bilinear & Trilinear Resampling Precision
    // -------------------------------------------------------------------------
    {
        // 2D Bilinear test on a 2x2 grid: [0, 1; 2, 3]
        std::vector<float> grid2D = {0.0f, 1.0f, 2.0f, 3.0f};
        float midSample = bilinear_sample_2d<float>(grid2D, 2, 2, 0.5f, 0.5f);
        if (std::abs(midSample - 1.5f) > 1e-5f) {
            return fail("Bilinear sample midpoint != 1.5");
        }

        // 3D Trilinear test on a 2x2x2 grid
        std::vector<float> grid3D = {
            0.0f, 1.0f,
            2.0f, 3.0f,

            4.0f, 5.0f,
            6.0f, 7.0f
        };
        float centerSample3D = trilinear_sample_3d(grid3D, 2, 0.5f, 0.5f, 0.5f);
        if (std::abs(centerSample3D - 3.5f) > 1e-5f) {
            return fail("Trilinear sample centroid != 3.5");
        }

        std::printf("[VariableRateStageEngine] Test 2 (Resampling Precision) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Preset 22 Registration & Variable-Rate Fluid Evaluation
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 22) {
            return fail("sculpturePresets().size() < 22");
        }

        const epi_sculpt::SculpturePreset* targetPreset = nullptr;
        for (const auto& p : presets) {
            if (p.name == "Volumetric Anisotropic Media Nebula") {
                targetPreset = &p;
                break;
            }
        }
        if (!targetPreset) return fail("Preset not found");
        const auto& p22 = *targetPreset;
        
        if (p22.params.auxiliaryResolutionScale != StageResolutionScale::Half) {
            return fail("Preset 22 auxiliary resolution scale != Half");
        }
        if (p22.params.fogAnisotropy != 0.65f) {
            return fail("Preset 22 fogAnisotropy != 0.65");
        }

        SculptureProgram prog22(p22.params);
        SculptureSnapshot snap22 = prog22.evaluate(0.0f, 0.0f);
        if (snap22.spatialBuffer.empty()) {
            return fail("Preset 22 spatial voxel buffer is empty");
        }
        // At StageResolutionScale::Half, grid size is 25x25x25 = 15,625
        if (snap22.spatialBuffer.size() != 15625) {
            return fail("Preset 22 spatial buffer size != 15625 (25^3)");
        }

        std::printf("[VariableRateStageEngine] Test 3 (Preset 22 & Fluid Evaluation) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Event Bus Integration (Strategy & Scale Cycling)
    // -------------------------------------------------------------------------
    {
        SculptureEventBus bus;
        bool strategyFired = false;
        bool scaleFired = false;

        bus.subscribe([&](const SculptureEvent& ev) {
            std::visit([&](const auto& e) {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, EventRenderStrategyCycle>) {
                    strategyFired = true;
                } else if constexpr (std::is_same_v<T, EventResolutionScaleCycle>) {
                    scaleFired = true;
                }
            }, ev);
        });

        bus.post(EventRenderStrategyCycle{});
        if (!strategyFired) return fail("EventRenderStrategyCycle not delivered");

        bus.post(EventResolutionScaleCycle{});
        if (!scaleFired) return fail("EventResolutionScaleCycle not delivered");

        std::printf("[VariableRateStageEngine] Test 4 (Event Bus Strategy & Scale) PASSED\n");
    }

    std::printf("[VariableRateStageEngine] ALL TESTS PASSED SUCCESSFULLY!\n");
    return 0;
}
