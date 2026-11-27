#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureFractalCatalog.h"
#include "SculptureGpuAbi.h"
#include "epi/core/complex.hpp"

#include <cmath>
#include <cstdio>
#include <vector>
#include <string_view>
#include <cassert>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[HyperbolicExponentialHomotopy] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Complex Core Homotopy Function Invariants
    // -------------------------------------------------------------------------
    {
        epi::Complexf z{0.75f, 0.50f};
        
        // At lambda = 0: H(z, 0) == sinh(z)
        epi::Complexf h0 = epi::homotopy_sinh_exp(z, 0.0f);
        epi::Complexf s = epi::sinh(z);
        if (std::abs(h0.re - s.re) > 1e-6f || std::abs(h0.im - s.im) > 1e-6f) {
            return fail("homotopy_sinh_exp(z, 0.0f) != sinh(z)");
        }

        // At lambda = 1: H(z, 1) == exp(z)
        epi::Complexf h1 = epi::homotopy_sinh_exp(z, 1.0f);
        epi::Complexf e = epi::exp(z);
        if (std::abs(h1.re - e.re) > 1e-6f || std::abs(h1.im - e.im) > 1e-6f) {
            return fail("homotopy_sinh_exp(z, 1.0f) != exp(z)");
        }

        // Midpoint lambda = 0.5: H(z, 0.5) == 0.5*sinh(z) + 0.5*exp(z)
        epi::Complexf h_mid = epi::homotopy_sinh_exp(z, 0.5f);
        epi::Complexf expected_mid = s * 0.5f + e * 0.5f;
        if (std::abs(h_mid.re - expected_mid.re) > 1e-6f || std::abs(h_mid.im - expected_mid.im) > 1e-6f) {
            return fail("homotopy_sinh_exp(z, 0.5f) != 0.5*sinh + 0.5*exp");
        }

        // Continuity across lambda in [0, 1] on a grid
        for (float re = -1.5f; re <= 1.5f; re += 0.5f) {
            for (float im = -1.5f; im <= 1.5f; im += 0.5f) {
                epi::Complexf grid_z{re, im};
                epi::Complexf prev_val = epi::homotopy_sinh_exp(grid_z, 0.0f);
                for (float lambda = 0.1f; lambda <= 1.0f; lambda += 0.1f) {
                    epi::Complexf cur_val = epi::homotopy_sinh_exp(grid_z, lambda);
                    if (!std::isfinite(cur_val.re) || !std::isfinite(cur_val.im)) {
                        return fail("Non-finite value encountered in homotopy sweep");
                    }
                    float step_dist = std::hypot(cur_val.re - prev_val.re, cur_val.im - prev_val.im);
                    if (step_dist > 5.0f) {
                        return fail("Excessive step discontinuity in homotopy sweep");
                    }
                    prev_val = cur_val;
                }
            }
        }
        std::printf("[HyperbolicExponentialHomotopy] Test 1 (Math Invariants) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Fractal Catalog & OpenCL Code Resolution
    // -------------------------------------------------------------------------
    {
        if (SculptureFractalCatalog::getInnerName(33) != "homotopy_sinh_exp") {
            return fail("Catalog inner 33 name != homotopy_sinh_exp");
        }

        auto clCode = SculptureFractalCatalog::getInnerClCode(33);
        if (clCode.find("sinh") == std::string_view::npos || clCode.find("exp") == std::string_view::npos) {
            return fail("Catalog inner 33 OpenCL code missing sinh/exp components");
        }
        std::printf("[HyperbolicExponentialHomotopy] Test 2 (Catalog Resolution) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Program Execution & Snapshot Boundedness
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::HyperbolicExponentialHomotopy;
        params.reduction = ReductionMode::Torus;
        params.seedType = SeedType::Border;
        params.colorEffect = ColorEffectType::ThinFilmIridescence;
        params.feedbackIterations = 4;
        params.worldScale = 1.0f;

        SculptureProgram program(params);
        SculptureSnapshot snapshot = program.evaluate(0.0f, 0.0f);

        for (std::size_t i = 0; i < kSampleCount; ++i) {
            const auto& sample = snapshot.samples[i];
            if (!std::isfinite(sample.x) || !std::isfinite(sample.y) || !std::isfinite(sample.z)) {
                return fail("Sample contains NaN/Inf position");
            }
            if (!std::isfinite(sample.r) || !std::isfinite(sample.g) || !std::isfinite(sample.b)) {
                return fail("Sample contains NaN/Inf color");
            }
            if (std::abs(sample.x) > 10.0f || std::abs(sample.y) > 10.0f || std::abs(sample.z) > 10.0f) {
                return fail("Sample position exceeds conservative bounds");
            }
        }
        std::printf("[HyperbolicExponentialHomotopy] Test 3 (Program Execution) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Preset Catalog Registration & Reflection
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 20) {
            return fail("sculpturePresets().size() < 20");
        }

        const epi_sculpt::SculpturePreset* targetPreset = nullptr;
        for (const auto& p : presets) {
            if (p.name == "Hyperbolic-Exponential Homotopy Cascade") {
                targetPreset = &p;
                break;
            }
        }
        if (!targetPreset) return fail("Preset not found");
        const auto& p20 = *targetPreset;

        SculptureProgram prog20(p20.params);
        SculptureSnapshot snap20 = prog20.evaluate(0.5f, 0.0f);
        
        bool nonZeroFound = false;
        for (std::size_t i = 0; i < kSampleCount; ++i) {
            if (std::abs(snap20.samples[i].x) > 1e-4f || std::abs(snap20.samples[i].y) > 1e-4f || std::abs(snap20.samples[i].z) > 1e-4f) {
                nonZeroFound = true;
                break;
            }
        }
        if (!nonZeroFound) {
            return fail("Preset 20 produced only zero coordinates");
        }

        std::printf("[HyperbolicExponentialHomotopy] Test 4 (Preset Registration) PASSED\n");
    }

    std::printf("[HyperbolicExponentialHomotopy] ALL TESTS PASSED SUCCESSFULLY!\n");
    return 0;
}
