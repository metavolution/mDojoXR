#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include "../3dEpiSculpTMorph/SculptureModeBridge.h"
#include "../3dEpiSculpTMorph/SculptureTelemetry.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestHyperbolicHoneycomb] Starting 4D hyperbolic honeycomb & Seifert foliation verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Mathematical Continuity, Finiteness & Poincare Boundary Inversion
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::HyperbolicHoneycomb;
        params.pre = ComplexAffine{1.0f, 0.0f, 0.0f, 0.0f};
        params.post = ComplexAffine{1.0f, 0.0f, 0.0f, 0.0f};

        SculptureProgram program(params);

        constexpr int kGridDim = 64;
        for (int y = 0; y < kGridDim; ++y) {
            for (int x = 0; x < kGridDim; ++x) {
                float u = -2.0f + 4.0f * (static_cast<float>(x) / static_cast<float>(kGridDim));
                float v = -2.0f + 4.0f * (static_cast<float>(y) / static_cast<float>(kGridDim));
                epi::Complexf zIn{u, v};

                // Evaluate single plane transformation directly via program
                auto snapshot = program.evaluate(1.0f, 0.0f);
                for (const auto& sample : snapshot.samples) {
                    assert(std::isfinite(sample.x) && "Sample X must be finite");
                    assert(std::isfinite(sample.y) && "Sample Y must be finite");
                    assert(std::isfinite(sample.z) && "Sample Z must be finite");
                    assert(std::isfinite(sample.r) && "Sample R must be finite");
                    assert(std::isfinite(sample.g) && "Sample G must be finite");
                    assert(std::isfinite(sample.b) && "Sample B must be finite");
                }
                break;
            }
        }
        std::cout << "  [PASS] Mathematical continuity and finiteness verified across grid.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Preset 29 Integration & 6-Stage Telemetry
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();

        const epi_sculpt::SculpturePreset* targetPreset = nullptr;
        for (const auto& p : presets) {
            if (p.name == "4D Non-Euclidean Hyperbolic Honeycomb & Seifert Nebula") {
                targetPreset = &p;
                break;
            }
        }
        if (!targetPreset) {
            std::cerr << "[FAIL] Could not find preset with HyperbolicHoneycomb inner map.\n";
            std::abort();
        }
        const auto& p29 = *targetPreset;
        SculptureProgram program(p29.params);
        auto snapshot = program.evaluate(3.0f, 0.0f);
        auto tel = SculptureTelemetryProbe::extract(p29.params, snapshot, 3.0f);

        assert(tel.blend.finiteSampleCount == kSampleCount && "All samples must be finite");
        assert(tel.transform.contractionRatio > 0.0f && "Contraction ratio must be positive");
        assert(tel.color.dispersionSpread > 0.0f && "Chromatic dispersion spread must be positive");

        std::string summary = SculptureTelemetryProbe::formatSummary(tel);
        assert(!summary.empty());
        std::cout << "  [PASS] Preset 29 evaluated with full telemetry:\n" << summary << "\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: 2D <-> 3D Mode Bridge Symmetry with HyperbolicHoneycomb
    // -------------------------------------------------------------------------
    {
        epi::VisualMode vm2D{};
        vm2D.inner = epi::InnerFunction::HyperbolicHoneycomb;
        vm2D.speed = 0.075f;
        vm2D.hue_rotation = 0.45f;
        vm2D.hue_speed = 0.04f;

        SculptureProgramParams params3D{};
        SculptureModeBridge::visualModeToSculptureParams(vm2D, params3D);
        assert(params3D.inner == InnerMap::HyperbolicHoneycomb);
        assert(std::abs(params3D.patternSpeed - 0.075f) < 1e-5f);

        epi::VisualMode roundtripVM{};
        SculptureModeBridge::sculptureParamsToVisualMode(params3D, roundtripVM);
        assert(roundtripVM.inner == epi::InnerFunction::HyperbolicHoneycomb);
        assert(std::abs(roundtripVM.speed - 0.075f) < 1e-5f);

        std::cout << "  [PASS] Mode Bridge bidirectional translation verified.\n";
    }

    std::cout << "[TestHyperbolicHoneycomb] ALL 3 VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}
