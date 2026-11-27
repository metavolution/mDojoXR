#include "../3dEpiSculpTMorph/SculptureLodEngine.h"
#include <cassert>
#include <iostream>
#include <cmath>

using namespace epi_sculpt;

namespace {

void assertFloatEqual(float actual, float expected, float eps, const std::string& name) {
    if (std::abs(actual - expected) > eps) {
        std::cerr << "[FAIL] Mismatch for " << name 
                  << ": expected " << expected << ", got " << actual 
                  << " (diff = " << std::abs(actual - expected) << ")\n";
        assert(false);
    }
}

} // namespace

int main() {
    std::cout << "[TestSculptureLodGovernor] Starting adaptive performance governor verification...\n";

    SculptureBoundingVolume bounds{};
    bounds.center = SculptureVec3{0.0f, 0.0f, 0.0f};
    bounds.boundingRadius = 1.0f;
    bounds.valid = true;

    SculptureVec3 closeCamera{0.0f, 0.0f, 2.0f}; // Close view (< 4.0m): distance-based LOD is LOD0

    // -------------------------------------------------------------------------
    // Test 1: Nominal Steady-State Performance
    // -------------------------------------------------------------------------
    {
        SculptureLodGovernor governor;
        governor.reset();

        LodGovernorDecision dec = governor.update(bounds, closeCamera, 16.0f, 1U);
        assert(dec.tier == SculptureLodTier::LOD0_Full);
        assert(dec.sampleStride == 1U);
        assert(dec.seedResolution == StageResolutionScale::Full);
        assertFloatEqual(dec.radiusCompensation, 1.0f, 1e-4f, "radiusCompensation LOD0");
        assert(!dec.isThrottled);

        // Run 60 frames under budget
        for (std::uint64_t f = 2; f <= 60; ++f) {
            dec = governor.update(bounds, closeCamera, 15.5f, f);
            assert(dec.tier == SculptureLodTier::LOD0_Full);
            assert(dec.sampleStride == 1U);
        }

        std::cout << "  [PASS] Test 1: Nominal steady-state performance maintained.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Telemetry Over-Budget Throttling
    // -------------------------------------------------------------------------
    {
        LodGovernorConfig cfg{};
        cfg.targetFrameTimeMs = 16.6667f;
        cfg.cooldownFrames = 10U; // Fast transition for test
        cfg.throttleThresholdFactor = 1.15f; // > 19.16ms throttles
        cfg.promoteThresholdFactor = 0.80f;

        SculptureLodGovernor governor(cfg);
        governor.reset();

        // Introduce heavy frame load: 25ms per frame
        LodGovernorDecision dec{};
        for (std::uint64_t f = 1; f <= 15; ++f) {
            dec = governor.update(bounds, closeCamera, 25.0f, f);
        }

        // Governor must have demoted to LOD1
        assert(dec.tier == SculptureLodTier::LOD1_Medium);
        assert(dec.sampleStride == 2U);
        assert(dec.seedResolution == StageResolutionScale::Half);
        assertFloatEqual(dec.radiusCompensation, 1.41421356f, 1e-4f, "radiusCompensation LOD1");
        assert(dec.isThrottled);

        // Continue heavy load for another cooldown cycle
        for (std::uint64_t f = 16; f <= 30; ++f) {
            dec = governor.update(bounds, closeCamera, 25.0f, f);
        }

        // Governor must have demoted further to LOD2
        assert(dec.tier == SculptureLodTier::LOD2_Low);
        assert(dec.sampleStride == 4U);
        assert(dec.seedResolution == StageResolutionScale::Quarter);
        assertFloatEqual(dec.radiusCompensation, 2.0f, 1e-4f, "radiusCompensation LOD2");
        assert(dec.isThrottled);

        std::cout << "  [PASS] Test 2: Over-budget telemetry correctly throttles LOD0 -> LOD1 -> LOD2.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Headroom Recovery with Hysteresis Cooldown
    // -------------------------------------------------------------------------
    {
        LodGovernorConfig cfg{};
        cfg.targetFrameTimeMs = 16.6667f;
        cfg.cooldownFrames = 10U;

        SculptureLodGovernor governor(cfg);
        governor.reset();

        // Drive governor into LOD2
        for (std::uint64_t f = 1; f <= 25; ++f) {
            (void)governor.update(bounds, closeCamera, 28.0f, f);
        }
        assert(governor.currentTier() == SculptureLodTier::LOD2_Low);

        // Performance recovers drastically to 10ms (< 0.80 * 16.66ms = 13.33ms)
        LodGovernorDecision dec{};
        for (std::uint64_t f = 26; f <= 40; ++f) {
            dec = governor.update(bounds, closeCamera, 10.0f, f);
        }

        // Must have promoted to LOD1
        assert(dec.tier == SculptureLodTier::LOD1_Medium);

        // Continue excellent performance past another cooldown
        for (std::uint64_t f = 41; f <= 55; ++f) {
            dec = governor.update(bounds, closeCamera, 10.0f, f);
        }

        // Must have fully restored to LOD0
        assert(dec.tier == SculptureLodTier::LOD0_Full);
        assert(dec.sampleStride == 1U);
        assert(dec.seedResolution == StageResolutionScale::Full);

        std::cout << "  [PASS] Test 3: Telemetry headroom smoothly restores LOD2 -> LOD1 -> LOD0.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Distance Constraint Clamping
    // -------------------------------------------------------------------------
    {
        LodGovernorConfig cfg{};
        cfg.enableDistanceDrivenLod = true;
        cfg.enableTelemetryDrivenLod = true;

        SculptureLodGovernor governor(cfg);
        governor.reset();

        // Camera at medium-far distance: dist = 15m (farDistance = 12m) -> LOD2_Low
        SculptureVec3 distantCamera{0.0f, 0.0f, 15.0f};

        // Frame times are super fast (5ms), but distance enforces low LOD
        LodGovernorDecision dec = governor.update(bounds, distantCamera, 5.0f, 1U);
        assert(dec.tier == SculptureLodTier::LOD2_Low);
        assert(dec.sampleStride == 4U);

        // Camera past cull distance: dist = 30m (cullDistance = 25m) -> LOD_Culled
        SculptureVec3 culledCamera{0.0f, 0.0f, 30.0f};
        LodGovernorDecision cullDec = governor.update(bounds, culledCamera, 5.0f, 2U);
        assert(cullDec.tier == SculptureLodTier::LOD_Culled);
        assert(cullDec.sampleStride == 0U);

        std::cout << "  [PASS] Test 4: Distance constraint limits detail regardless of telemetry headroom.\n";
    }

    std::cout << "[TestSculptureLodGovernor] ALL 4 VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}
