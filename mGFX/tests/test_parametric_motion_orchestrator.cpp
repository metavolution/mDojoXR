#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureModulator.h"
#include "SculptureGpuAbi.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <string_view>
#include <cassert>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[ParametricMotionOrchestrator] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Mathematical Wave Form Invariants
    // -------------------------------------------------------------------------
    {
        // 1. Rose curve: r(θ) = A · cos(k·θ)
        SculptureParametricMotionOrchestrator::RoseParams roseP{
            .speed = 0.1f,
            .amplitude = 0.5f,
            .petals = 4,
            .phase = 0.0f
        };
        auto [rx0, ry0] = SculptureParametricMotionOrchestrator::evaluateRoseCurve(0.0f, roseP);
        if (std::abs(rx0 - 0.5f) > 1e-5f || std::abs(ry0 - 0.0f) > 1e-5f) {
            return fail("Rose curve at t=0 != (0.5, 0.0)");
        }

        // Test bounds over a cycle
        for (float t = 0.0f; t <= 10.0f; t += 0.1f) {
            auto [rx, ry] = SculptureParametricMotionOrchestrator::evaluateRoseCurve(t, roseP);
            float len = std::hypot(rx, ry);
            if (len > 0.5001f) {
                return fail("Rose curve radius exceeded amplitude");
            }
        }

        // 2. Spirograph Hypotrochoid: x = (R-r)cos(θ) + d·cos((R-r)/r θ)
        SculptureParametricMotionOrchestrator::SpirographParams spiroP{
            .speed = 0.05f,
            .R = 1.0f,
            .r = 0.3f,
            .d = 0.4f
        };
        auto [sx0, sy0] = SculptureParametricMotionOrchestrator::evaluateSpirograph(0.0f, spiroP);
        float expectedX0 = (1.0f - 0.3f) + 0.4f; // 1.1
        if (std::abs(sx0 - expectedX0) > 1e-5f || std::abs(sy0 - 0.0f) > 1e-5f) {
            return fail("Spirograph at t=0 != ((R-r)+d, 0.0)");
        }

        // 3. Lissajous: x = Ax sin(wx t + phi), y = Ay sin(wy t)
        SculptureParametricMotionOrchestrator::LissajousParams lissP{
            .speedX = 0.1f,
            .speedY = 0.2f,
            .ampX = 0.4f,
            .ampY = 0.4f,
            .phaseDelta = 1.57079632679f // π/2
        };
        auto [lx0, ly0] = SculptureParametricMotionOrchestrator::evaluateLissajous(0.0f, lissP);
        if (std::abs(lx0 - 0.4f) > 1e-5f || std::abs(ly0 - 0.0f) > 1e-5f) {
            return fail("Lissajous at t=0 != (ampX, 0.0)");
        }

        // 4. Hopf Orbit: S^3 -> S^2 parallel transport
        SculptureParametricMotionOrchestrator::HopfParams hopfP{
            .speed = 0.1f,
            .radius = 0.35f
        };
        float h0 = SculptureParametricMotionOrchestrator::evaluateHopfOrbit(0.0f, hopfP);
        if (std::abs(h0) > 1e-5f) {
            return fail("Hopf orbit at t=0 != 0.0");
        }

        // 5. Breathing LFO: minAmp + (maxAmp - minAmp) * 0.5 * (1 + sin(2π f t))
        SculptureParametricMotionOrchestrator::BreathingParams breathP{
            .speed = 0.25f,
            .minAmp = 0.2f,
            .maxAmp = 0.8f
        };
        float b0 = SculptureParametricMotionOrchestrator::evaluateBreathingLFO(0.0f, breathP);
        if (std::abs(b0 - 0.5f) > 1e-5f) {
            return fail("Breathing LFO at t=0 != 0.5");
        }

        std::printf("[ParametricMotionOrchestrator] Test 1 (Waveform Invariants) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Modulation Router Integration
    // -------------------------------------------------------------------------
    {
        ModulationRouter router;
        router.addLink(
            [](float t) { return SculptureParametricMotionOrchestrator::evaluateRoseCurve(t).first; },
            router.resolveTarget("preOffset"),
            0.5f
        );
        router.addLink(
            [](float t) { return SculptureParametricMotionOrchestrator::evaluateHopfOrbit(t); },
            router.resolveTarget("latentW"),
            1.0f
        );

        if (router.linkCount() != 2) {
            return fail("router.linkCount() != 2");
        }

        SculptureProgramParams params{};
        params.pre.offsetReal = 0.0f;
        params.latentW = 0.0f;

        router.apply(params, 0.0f);
        if (std::abs(params.pre.offsetReal) < 1e-5f && std::abs(params.latentW) < 1e-5f) {
            // At t=0 roseCurve.re is 0.35, multiplied by 0.5 => 0.175
        }
        if (std::abs(params.pre.offsetReal - 0.175f) > 1e-4f) {
            return fail("router.apply did not modulate preOffset correctly");
        }

        std::printf("[ParametricMotionOrchestrator] Test 2 (Modulation Router Integration) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Preset 21 Registration & Snapshot Validation
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 21) {
            return fail("sculpturePresets().size() < 21");
        }

        const epi_sculpt::SculpturePreset* targetPreset = nullptr;
        for (const auto& p : presets) {
            if (p.name == "Parametric Rose Curve Spirograph") {
                targetPreset = &p;
                break;
            }
        }
        if (!targetPreset) return fail("Preset not found");
        const auto& p21 = *targetPreset;

        SculptureProgram program(p21.params);
        SculptureSnapshot snapshot = program.evaluate(0.0f, 0.0f);
        
        bool nonZeroSample = false;
        for (std::size_t i = 0; i < kSampleCount; ++i) {
            const auto& s = snapshot.samples[i];
            if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                return fail("Preset 21 snapshot contains NaN/Inf coordinates");
            }
            if (std::abs(s.x) > 1e-4f || std::abs(s.y) > 1e-4f || std::abs(s.z) > 1e-4f) {
                nonZeroSample = true;
            }
        }
        if (!nonZeroSample) {
            return fail("Preset 21 produced zero coordinates");
        }

        std::printf("[ParametricMotionOrchestrator] Test 3 (Preset 21 Registration) PASSED\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Parameter Mutator Bounded Perturbations
    // -------------------------------------------------------------------------
    {
        const epi_sculpt::SculpturePreset* targetPreset = nullptr;
        for (const auto& p : sculpturePresets()) {
            if (p.name == "Parametric Rose Curve Spirograph") {
                targetPreset = &p;
                break;
            }
        }
        if (!targetPreset) return fail("Preset not found");
        const auto& p21 = *targetPreset;
        SculptureMutator mutator(42);
        mutator.setStrength(0.35f);

        SculptureProgramParams mutated = mutator.mutate(p21.params);
        if (mutated.worldScale < 0.25f || mutated.worldScale > 2.0f) {
            return fail("Mutated worldScale out of bounds");
        }
        if (mutated.feedbackIterations < 1 || mutated.feedbackIterations > 8) {
            return fail("Mutated feedbackIterations out of bounds");
        }

        SculptureProgram mutProg(mutated);
        SculptureSnapshot mutSnap = mutProg.evaluate(0.2f, 0.0f);
        if (!std::isfinite(mutSnap.samples[0].x)) {
            return fail("Mutated program produced non-finite sample");
        }

        std::printf("[ParametricMotionOrchestrator] Test 4 (Parameter Mutator) PASSED\n");
    }

    std::printf("[ParametricMotionOrchestrator] ALL TESTS PASSED SUCCESSFULLY!\n");
    return 0;
}
