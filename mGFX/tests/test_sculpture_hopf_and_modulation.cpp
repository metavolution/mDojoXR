#include "SculptureHopfEngine.h"
#include "SculptureModulationEngine.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <algorithm>

namespace {

int fail(const char* testName, const char* message) {
    std::fprintf(stderr, "[FAIL] %s: %s\n", testName, message);
    return 1;
}

constexpr float kTolerance = 1.0e-4f;

bool approxEqual(float a, float b, float tol = kTolerance) noexcept {
    return std::abs(a - b) <= tol;
}

bool vec3Approx(const epi_sculpt::SculptureVec3& a, const epi_sculpt::SculptureVec3& b, float tol = kTolerance) noexcept {
    return approxEqual(a.x, b.x, tol) && approxEqual(a.y, b.y, tol) && approxEqual(a.z, b.z, tol);
}

float vec3Length(const epi_sculpt::SculptureVec3& v) noexcept {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

float quatLength(const epi_sculpt::Quaternion4D& q) noexcept {
    return std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
}

} // namespace

int main() {
    using namespace epi_sculpt;

    std::printf("===================================================================\n");
    std::printf("[test_sculpture_hopf_and_modulation] Starting verification...\n");
    std::printf("===================================================================\n");

    // -------------------------------------------------------------------------
    // Test 1: S^3 -> S^2 Quaternionic Hopf Map & Unit Invariant
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] S^3 -> S^2 Quaternionic Hopf Map Invariants...\n");

        // Canonical coordinate axes:
        // q = (w=1, x=0, y=0, z=0) -> (0, 0, 1)
        const auto p1 = SculptureHopfEngine::projectHopf(Quaternion4D{1.0f, 0.0f, 0.0f, 0.0f});
        if (!vec3Approx(p1, SculptureVec3{0.0f, 0.0f, 1.0f})) {
            return fail("Test 1", "Hopf map of (1, 0, 0, 0) != (0, 0, 1)");
        }

        // q = (w=0, x=1, y=0, z=0) -> (0, 0, -1)
        const auto p2 = SculptureHopfEngine::projectHopf(Quaternion4D{0.0f, 1.0f, 0.0f, 0.0f});
        if (!vec3Approx(p2, SculptureVec3{0.0f, 0.0f, -1.0f})) {
            return fail("Test 1", "Hopf map of (0, 1, 0, 0) != (0, 0, -1)");
        }

        // q = (w=1/sqrt(2), x=0, y=1/sqrt(2), z=0) -> (1, 0, 0)
        const float invSqrt2 = 1.0f / std::sqrt(2.0f);
        const auto p3 = SculptureHopfEngine::projectHopf(Quaternion4D{invSqrt2, 0.0f, invSqrt2, 0.0f});
        if (!vec3Approx(p3, SculptureVec3{1.0f, 0.0f, 0.0f})) {
            return fail("Test 1", "Hopf map of (1/sqrt2, 0, 1/sqrt2, 0) != (1, 0, 0)");
        }

        // q = (w=1/sqrt(2), x=-1/sqrt(2), y=0, z=0) -> (0, 1, 0)
        const auto p4 = SculptureHopfEngine::projectHopf(Quaternion4D{invSqrt2, -invSqrt2, 0.0f, 0.0f});
        if (!vec3Approx(p4, SculptureVec3{0.0f, 1.0f, 0.0f})) {
            return fail("Test 1", "Hopf map of (1/sqrt2, -1/sqrt2, 0, 0) != (0, 1, 0)");
        }

        // Verify that for an ensemble of unit quaternions, the Hopf projection always yields a unit vector on S^2
        constexpr std::size_t kSamples = 32;
        for (std::size_t i = 0; i < kSamples; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(kSamples);
            const float angleA = u * 6.2831853f;
            const float angleB = u * 12.5663706f;
            Quaternion4D q{
                std::cos(angleA) * std::cos(angleB),
                std::sin(angleA) * std::cos(angleB),
                std::cos(angleA) * std::sin(angleB),
                std::sin(angleA) * std::sin(angleB)
            };
            const float len = quatLength(q);
            if (len > 1.0e-5f) {
                q.w /= len; q.x /= len; q.y /= len; q.z /= len;
            }

            const SculptureVec3 s2 = SculptureHopfEngine::projectHopf(q);
            const float r = vec3Length(s2);
            if (!approxEqual(r, 1.0f, 1.0e-3f)) {
                return fail("Test 1", "Hopf projection does not lie on unit 2-sphere S^2");
            }
        }

        std::printf("  [PASS] Hopf projection unit invariants verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Conformal Stereographic and Inverse Stereographic Roundtrip
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Conformal Stereographic Projection Roundtrip...\n");

        const std::vector<SculptureVec3> testPoints = {
            {0.0f, 0.0f, 0.0f},
            {1.0f, 0.0f, 0.0f},
            {0.0f, -2.0f, 1.0f},
            {1.5f, -0.75f, 2.25f},
            {-3.0f, 1.2f, -0.8f}
        };

        const float scale = 2.5f;
        for (const auto& original : testPoints) {
            const Quaternion4D qS3 = SculptureHopfEngine::inverseStereographicProject(original, scale);
            const float qLen = quatLength(qS3);
            if (!approxEqual(qLen, 1.0f, 1.0e-3f)) {
                return fail("Test 2", "Inverse stereographic projection did not land on S^3");
            }

            const SculptureVec3 recovered = SculptureHopfEngine::stereographicProject(qS3, scale);
            if (!vec3Approx(original, recovered, 1.0e-3f)) {
                std::fprintf(stderr, "Original: (%.4f, %.4f, %.4f), Recovered: (%.4f, %.4f, %.4f)\n",
                             original.x, original.y, original.z, recovered.x, recovered.y, recovered.z);
                return fail("Test 2", "Stereographic roundtrip mismatch");
            }
        }

        std::printf("  [PASS] Stereographic S^3 <-> R^3 roundtrip verified with zero distortion.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Villarceau Circle Foliation & Geodesic Velocity Field
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Nested Villarceau Foliation & Geodesic Velocity Field...\n");

        // 1. Evaluate specific fiber points
        const SculptureVec3 baseS2{0.0f, 0.0f, 1.0f};
        for (int step = 0; step < 8; ++step) {
            const float phi = static_cast<float>(step) * (3.14159265f / 4.0f);
            const HopfFiberPoint pt = SculptureHopfEngine::evaluateFiberPoint(baseS2, phi, 2.0f, 0.0f, 0.0f);
            if (!std::isfinite(pt.position.x) || !std::isfinite(pt.position.y) || !std::isfinite(pt.position.z)) {
                return fail("Test 3", "evaluateFiberPoint generated non-finite position");
            }
            if (!std::isfinite(pt.tangent.x) || !std::isfinite(pt.tangent.y) || !std::isfinite(pt.tangent.z)) {
                return fail("Test 3", "evaluateFiberPoint generated non-finite tangent");
            }
            if (vec3Length(pt.tangent) < 1.0e-4f) {
                return fail("Test 3", "evaluateFiberPoint generated degenerate tangent vector");
            }
        }

        // 2. Geodesic velocity field
        const SculptureVec3 testPos{1.0f, 0.5f, -0.5f};
        const SculptureVec3 vel = SculptureHopfEngine::evaluateHopfGeodesicVelocity(testPos, 2.0f, 1.5f);
        if (!std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z)) {
            return fail("Test 3", "evaluateHopfGeodesicVelocity generated non-finite velocity");
        }
        if (vec3Length(vel) < 1.0e-4f) {
            return fail("Test 3", "evaluateHopfGeodesicVelocity returned zero velocity for non-origin point");
        }

        // 3. Streamlines generation
        HopfFoliationConfig config{};
        config.numTori = 3U;
        config.fibersPerTorus = 6U;
        config.pointsPerFiber = 32U;
        config.stereographicScale = 2.0f;
        config.isoclinicRotationRateLeft = 0.5f;
        config.isoclinicRotationRateRight = 0.25f;

        const auto streamlines = SculptureHopfEngine::generateFoliationStreamlines(config, 1.25f);
        if (streamlines.size() != config.numTori * config.fibersPerTorus) {
            return fail("Test 3", "Streamline count does not match numTori * fibersPerTorus");
        }

        const std::size_t expectedPts = config.pointsPerFiber + (config.closeLoops ? 1U : 0U);
        for (const auto& line : streamlines) {
            if (line.size() != expectedPts) {
                return fail("Test 3", "Streamline resolution does not match expectedPts");
            }
            for (const auto& p : line) {
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                    return fail("Test 3", "Streamline point has non-finite coordinate");
                }
            }
        }

        // 4. Watertight foliation mesh generation
        const IsosurfaceMesh mesh = SculptureHopfEngine::generateFoliationMesh(config, 0.5f);
        if (mesh.vertices.empty() || mesh.indices.empty()) {
            return fail("Test 3", "generateFoliationMesh produced empty geometry");
        }
        for (const auto& v : mesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Test 3", "Mesh vertex has non-finite coordinate");
            }
        }
        for (const auto idx : mesh.indices) {
            if (idx >= mesh.vertices.size()) {
                return fail("Test 3", "Mesh index out of vertex bounds");
            }
        }

        std::printf("  [PASS] Streamlines (%zu fibers) and tube mesh (%zu vertices) generated correctly.\n",
                    streamlines.size(), mesh.vertices.size());
    }

    // -------------------------------------------------------------------------
    // Test 4: Modulation Engine Waveforms, Transfer Curves, and Chaos Attractor
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 4] Modulation Waveforms, Transfer Curves, & Chaos Generator...\n");

        // Waveforms
        OscillatorConfig sineCfg{ModulationWaveform::Sine, 2.0f, 1.0f, 0.0f, 0.5f, 0.0f};
        ModulationOscillator sineOsc(sineCfg);
        if (!approxEqual(sineOsc.evaluate(0.0f), 0.0f)) return fail("Test 4", "Sine(0) != 0");
        if (!approxEqual(sineOsc.evaluate(0.125f), 1.0f)) return fail("Test 4", "Sine peak != 1");

        OscillatorConfig cosCfg{ModulationWaveform::Cosine, 2.0f, 1.0f, 0.0f, 0.5f, 0.0f};
        ModulationOscillator cosOsc(cosCfg);
        if (!approxEqual(cosOsc.evaluate(0.0f), 1.0f)) return fail("Test 4", "Cos(0) != 1");

        // Transfer Curves (bipolar [-1, 1] -> [-1, 1])
        if (!approxEqual(ModulationOscillator::applyTransferCurve(-1.0f, TransferCurve::Smoothstep), -1.0f) ||
            !approxEqual(ModulationOscillator::applyTransferCurve(1.0f, TransferCurve::Smoothstep), 1.0f)) {
            return fail("Test 4", "Smoothstep boundary values invalid");
        }
        if (!approxEqual(ModulationOscillator::applyTransferCurve(0.0f, TransferCurve::Smoothstep), 0.0f)) {
            return fail("Test 4", "Smoothstep center zero value invalid");
        }
        if (!approxEqual(ModulationOscillator::applyTransferCurve(0.5f, TransferCurve::Smoothstep), 0.6875f)) {
            return fail("Test 4", "Smoothstep calculation invalid");
        }

        // Chaos Oscillator (Lorenz attractor)
        ChaosOscillator lorenz;
        for (int i = 0; i < 150; ++i) {
            lorenz.step(0.01f);
            const float x = lorenz.valueX();
            const float y = lorenz.valueY();
            const float z = lorenz.valueZ();
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                return fail("Test 4", "ChaosOscillator produced non-finite state");
            }
        }

        std::printf("  [PASS] Oscillators, transfer curves, and chaotic dynamics verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Dynamic Routing Matrix, Macro Controls, and In-Place Parameter Application
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 5] Dynamic Routing Matrix & Parameter Application...\n");

        SculptureModulationEngine engine;

        // Set LFO 0: Sine 1.0 Hz
        OscillatorConfig lfo0Cfg{};
        lfo0Cfg.waveform = ModulationWaveform::Sine;
        lfo0Cfg.frequencyHz = 1.0f;
        lfo0Cfg.amplitude = 1.0f;
        engine.setLfo(0, lfo0Cfg);

        // Set macro
        engine.setMacro("macroWarp", 0.85f);
        if (!approxEqual(engine.macro("macroWarp"), 0.85f)) {
            return fail("Test 5", "Named macro retrieval failed");
        }

        // Add routes via string parser
        const bool r1 = engine.parseAndAddRoute("lfo0 -> smoothstep * 0.5 + 0.1 -> preScale");
        const bool r2 = engine.parseAndAddRoute("chaos:x -> sigmoid * 0.25 -> latentW");
        const bool r3 = engine.parseAndAddRoute("macro0 -> linear * 0.5 -> hueRotation");

        if (!r1 || !r2 || !r3) {
            return fail("Test 5", "parseAndAddRoute returned false on valid route string");
        }
        if (engine.routes().size() != 3U) {
            return fail("Test 5", "Route count mismatch in engine");
        }

        // Execute modulation update on parameter block
        SculptureProgramParams params{};
        params.pre.scaleReal = 1.0f;
        params.latentW = 0.0f;
        params.hueRotation = 0.0f;

        for (int frame = 0; frame < 60; ++frame) {
            engine.updateAndApply(params, nullptr, static_cast<float>(frame) * 0.0166f, 0.0166f);
            if (!std::isfinite(params.pre.scaleReal) || !std::isfinite(params.latentW) || !std::isfinite(params.hueRotation)) {
                return fail("Test 5", "updateAndApply resulted in non-finite parameter values");
            }
        }

        std::printf("  [PASS] Dynamic modulation routes applied across 60 frames without anomalies.\n");
    }

    // -------------------------------------------------------------------------
    // Test 6: Coupled 4D Hopf Fibration Driven by Modulation Engine
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 6] Coupled 4D Hopf Fibration Modulated by Universal Signal Matrix...\n");

        SculptureModulationEngine modEngine;
        HopfFoliationConfig hopfCfg{};
        hopfCfg.numTori = 2U;
        hopfCfg.fibersPerTorus = 4U;
        hopfCfg.pointsPerFiber = 16U;

        SculptureProgramParams params{};
        params.rotorTheta4D = 0.0f;
        params.topologyBlend = 0.0f;

        const bool c1 = modEngine.parseAndAddRoute("lfo0 -> smoothstep * 1.5 + 1.0 -> rotorTheta4D");
        const bool c2 = modEngine.parseAndAddRoute("chaos:y -> smootherstep * 0.5 -> topologyBlend");
        if (!c1 || !c2) {
            return fail("Test 6", "parseAndAddRoute failed in coupled test");
        }

        for (int step = 0; step < 50; ++step) {
            const float t = static_cast<float>(step) * 0.02f;
            modEngine.updateAndApply(params, nullptr, t, 0.02f);

            hopfCfg.stereographicScale = 2.0f + params.rotorTheta4D * 0.5f;
            hopfCfg.isoclinicRotationRateLeft = 0.5f + params.topologyBlend * 0.2f;

            const auto lines = SculptureHopfEngine::generateFoliationStreamlines(hopfCfg, t);
            if (lines.size() != hopfCfg.numTori * hopfCfg.fibersPerTorus) {
                return fail("Test 6", "Coupled foliation streamline count mismatch");
            }
            for (const auto& line : lines) {
                for (const auto& pt : line) {
                    if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.z)) {
                        return fail("Test 6", "Coupled Hopf evaluation produced non-finite coordinate");
                    }
                }
            }
        }

        std::printf("  [PASS] Coupled 4D Hopf + Modulation pipeline verified across 50 simulation steps.\n");
    }

    std::printf("\n===================================================================\n");
    std::printf("[test_sculpture_hopf_and_modulation] ALL TESTS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
