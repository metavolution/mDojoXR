#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureFractalCatalog.h"
#include "SculptureModulator.h"
#include "SculptureMorphChoreographer.h"
#include "SculpturePresetLibrary.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[TopologicalHomotopy] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Mathematical Homotopy Invariants & Phase-Coherent Arcing
    // -------------------------------------------------------------------------
    {
        epi::Complexf zA = {1.0f, 0.5f};
        epi::Complexf zB = {-0.8f, 0.6f};
        epi::Complexf zOrig = {0.5f, -0.3f};

        auto h0 = SculptureFractalCatalog::evaluateHomotopy(zA, zB, zOrig, 0.0f);
        if (std::abs(h0.re - zA.re) > 1e-5f || std::abs(h0.im - zA.im) > 1e-5f) {
            return fail("Homotopy at t=0 did not equal zA");
        }

        auto h1 = SculptureFractalCatalog::evaluateHomotopy(zA, zB, zOrig, 1.0f);
        if (std::abs(h1.re - zB.re) > 1e-5f || std::abs(h1.im - zB.im) > 1e-5f) {
            return fail("Homotopy at t=1 did not equal zB");
        }

        // Test opposite phase vectors (pure cancellation under linear mix)
        epi::Complexf oppA = {1.0f, 0.0f};
        epi::Complexf oppB = {-1.0f, 0.0f};
        epi::Complexf midZ = {0.0f, 1.0f};
        auto hMid = SculptureFractalCatalog::evaluateHomotopy(oppA, oppB, midZ, 0.5f);
        
        // Linear mix would be (0, 0), but homotopy should produce non-zero phase-arced coordinate
        float midMag = hMid.magnitude();
        if (midMag < 0.10f) {
            return fail("Homotopy opposite-phase cancellation failed: midMag < 0.10");
        }

        // Test envelope boundedness
        float maxAllowed = std::max(oppA.magnitude(), oppB.magnitude()) * 1.30f;
        if (midMag > maxAllowed) {
            return fail("Homotopy magnitude exceeded bounding envelope");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Multi-Preset Topology Morph Sweep & Finite Coordinate Assurance
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 13) {
            return fail("kPresets size < 13 (Preset 13 missing)");
        }

        std::vector<std::pair<std::size_t, std::size_t>> testPairs = {
            {7, 8},   // Quaternionic Blossom <-> Poincare Hyperbolic
            {8, 10},  // Poincare Hyperbolic <-> Calabi-Yau Quintic
            {10, 11}, // Calabi-Yau Quintic <-> Kinetic Streamline
            {11, 12}, // Kinetic Streamline <-> Topological Homotopy Continuum
            {8, 12}   // Poincare Hyperbolic <-> Topological Homotopy Continuum
        };

        for (const auto& [srcIdx, dstIdx] : testPairs) {
            const auto& pSrc = presets[srcIdx];
            const auto& pDst = presets[dstIdx];

            for (int step = 0; step <= 10; ++step) {
                float t = static_cast<float>(step) / 10.0f;
                auto blendedParams = blendProgramParams(pSrc.params, pDst.params, t);

                SculptureProgram program(blendedParams);
                const auto snapshot = program.evaluate(1.0f + t * 0.1f, t);

                std::size_t activeSamples = 0;
                for (const auto& sample : snapshot.samples) {
                    if (sample.radius > 0.0f) {
                        activeSamples++;
                        if (!std::isfinite(sample.x) || !std::isfinite(sample.y) || !std::isfinite(sample.z)) {
                            return fail("Morph sweep generated non-finite coordinate (NaN/Inf)");
                        }
                        if (!std::isfinite(sample.vx) || !std::isfinite(sample.vy) || !std::isfinite(sample.vz)) {
                            return fail("Morph sweep generated non-finite velocity (NaN/Inf)");
                        }
                        if (sample.x < -100.0f || sample.x > 100.0f ||
                            sample.y < -100.0f || sample.y > 100.0f ||
                            sample.z < -100.0f || sample.z > 100.0f) {
                            return fail("Morph sweep sample coordinate exceeded safety bounds [-100, 100]");
                        }
                    }
                }

                if (activeSamples == 0) {
                    return fail("Morph sweep generated 0 active samples");
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Preset 13 Definition & Modulation Matrix Routing
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        const auto& p13 = presets[11];
        if (p13.name != "Topological Homotopy Continuum") {
            return fail("Preset 13 name mismatch");
        }

        if (p13.params.inner != InnerMap::PoincareHyperbolic ||
            p13.params.innerB != InnerMap::CalabiYauQuintic) {
            return fail("Preset 13 inner map pairing mismatch");
        }

        if (std::abs(p13.params.topologyBlend - 0.50f) > 1e-4f) {
            return fail("Preset 13 topologyBlend != 0.50");
        }

        // Test ModulationRouter
        ModulationRouter router;
        SculptureProgramParams testP = p13.params;
        auto target = router.resolveTarget("topologyBlend");
        if (!target) {
            return fail("ModulationRouter failed to resolve topologyBlend target");
        }
        target(testP, 0.20f);
        if (std::abs(testP.topologyBlend - 0.70f) > 1e-4f) {
            return fail("ModulationRouter failed to apply delta to topologyBlend");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: SO(4) Dual-Isoclinic Quaternion Slerp & Geodesic Invariants
    // -------------------------------------------------------------------------
    {
        std::printf("[Test 4] Testing SO(4) quaternion Slerp & double-isoclinic geodesic interpolation...\n");
        const std::array<float, 4> q0 = {1.0f, 0.0f, 0.0f, 0.0f};
        const std::array<float, 4> q1 = {0.0f, 0.0f, 0.0f, 1.0f};

        // Metric boundary conditions
        const auto s0 = SculptureMorphChoreographer::quaternionSlerp(q0, q1, 0.0f);
        if (std::abs(s0[0] - 1.0f) > 1e-5f || std::abs(s0[3]) > 1e-5f) {
            return fail("quaternionSlerp at t=0 did not equal q0");
        }

        const auto s1 = SculptureMorphChoreographer::quaternionSlerp(q0, q1, 1.0f);
        if (std::abs(s1[3] - 1.0f) > 1e-5f || std::abs(s1[0]) > 1e-5f) {
            return fail("quaternionSlerp at t=1 did not equal q1");
        }

        // Unit-norm preservation across 100 evaluation steps
        for (int step = 0; step <= 100; ++step) {
            float t = static_cast<float>(step) / 100.0f;
            const auto st = SculptureMorphChoreographer::quaternionSlerp(q0, q1, t);
            float norm = std::sqrt(st[0] * st[0] + st[1] * st[1] + st[2] * st[2] + st[3] * st[3]);
            if (std::abs(norm - 1.0f) > 1e-4f) {
                return fail("quaternionSlerp violated unit norm constraint ||q|| == 1.0");
            }
        }

        // Antipodal shortest-arc identification
        const std::array<float, 4> qNeg = {-0.0f, -0.0f, -0.0f, -1.0f};
        const auto sMidNeg = SculptureMorphChoreographer::quaternionSlerp(q0, qNeg, 0.5f);
        float normMid = std::sqrt(sMidNeg[0] * sMidNeg[0] + sMidNeg[1] * sMidNeg[1] + sMidNeg[2] * sMidNeg[2] + sMidNeg[3] * sMidNeg[3]);
        if (std::abs(normMid - 1.0f) > 1e-4f) {
            return fail("quaternionSlerp antipodal shortest-path failed unit norm");
        }

        // 4D rotor parameter interpolation
        float alphaOut = 0.0f, betaOut = 0.0f, thetaOut = 0.0f;
        SculptureMorphChoreographer::interpolateRotorSO4(
            0.0f, 0.0f, 0.0f,
            3.14159265f, 1.5707963f, 0.785398f,
            0.5f,
            alphaOut, betaOut, thetaOut
        );

        if (!std::isfinite(alphaOut) || !std::isfinite(betaOut) || !std::isfinite(thetaOut)) {
            return fail("interpolateRotorSO4 generated non-finite angles");
        }
        std::printf("  [PASS] SO(4) isoclinic Slerp and unit-norm geodesic properties verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Curated Homotopy Odyssey Tour Playlist & Morph Execution
    // -------------------------------------------------------------------------
    {
        std::printf("[Test 5] Testing curated topological homotopy tour synthesis...\n");
        SculpturePresetLibrary library;
        library.reload("/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/presets");

        SculptureMorphChoreographer choreographer;
        bool ok = library.buildCuratedTour(choreographer, "topological_soliton_homotopy_odyssey", 2.0f, 3.0f);
        if (!ok || choreographer.playlistSize() == 0) {
            return fail("Failed to build 'topological_soliton_homotopy_odyssey' tour");
        }

        choreographer.startPlaylist(false);
        for (int i = 0; i < 200; ++i) {
            choreographer.update(0.05f);
            const auto& p = choreographer.currentParams();
            if (!std::isfinite(p.rotorAlpha) || !std::isfinite(p.rotorBeta) || !std::isfinite(p.rotorTheta4D)) {
                return fail("Tour execution generated non-finite rotor angles");
            }
            if (!std::isfinite(p.topologyBlend) || p.topologyBlend < 0.0f || p.topologyBlend > 1.0f) {
                return fail("Tour execution generated invalid topologyBlend");
            }
        }
        std::printf("  [PASS] Curated tour successfully executed 200 simulation steps.\n");
    }

    std::printf("[TopologicalHomotopy] All tests PASS!\n");
    return 0;
}
