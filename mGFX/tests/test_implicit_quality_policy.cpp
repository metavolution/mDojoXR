#include "ImplicitQualityPolicy.h"

#include <cassert>
#include <iostream>
#include <limits>

using namespace epi_sculpt;

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Ray Steps Step-Down and Step-Up Governor
    // -------------------------------------------------------------------------
    {
        ImplicitQualityConfig config{};
        config.targetKernelMilliseconds = 8.0f;
        config.minimumRaySteps = 48U;
        config.maximumRaySteps = 160U;
        config.initialRaySteps = 128U;
        config.adjustmentStep = 16U;
        config.overloadSamples = 2U;
        config.recoverySamples = 4U;
        ImplicitQualityPolicy policy(config);

        assert(!policy.observeKernelMilliseconds(12.0f));
        assert(policy.raySteps() == 128U);
        assert(policy.observeKernelMilliseconds(12.0f));
        assert(policy.raySteps() == 112U);

        // A stable in-budget sample clears both hysteresis streaks.
        assert(!policy.observeKernelMilliseconds(8.0f));
        for (int i = 0; i < 3; ++i) {
            assert(!policy.observeKernelMilliseconds(4.0f));
        }
        assert(policy.observeKernelMilliseconds(4.0f));
        assert(policy.raySteps() == 128U);

        // Clamp at both quality bounds even under sustained pressure/recovery.
        for (int i = 0; i < 20; ++i) {
            (void)policy.observeKernelMilliseconds(20.0f);
        }
        assert(policy.raySteps() == 48U);
        for (int i = 0; i < 40; ++i) {
            (void)policy.observeKernelMilliseconds(1.0f);
        }
        assert(policy.raySteps() == 160U);

        assert(!policy.observeKernelMilliseconds(
            std::numeric_limits<float>::quiet_NaN()));
        assert(policy.raySteps() == 160U);
    }

    // -------------------------------------------------------------------------
    // Test 2: Dynamic Multi-Tier Adaptive Resolution Scaling
    // -------------------------------------------------------------------------
    {
        ImplicitQualityConfig config{};
        config.targetKernelMilliseconds = 8.0f;
        config.minimumRaySteps = 48U;
        config.maximumRaySteps = 160U;
        config.initialRaySteps = 128U;
        config.adjustmentStep = 16U;
        config.overloadSamples = 1U; // 1 sample per step for fast test progression
        config.recoverySamples = 1U;
        config.enableAdaptiveResolution = true;
        config.minResolutionScale = StageResolutionScale::Full;
        config.maxResolutionScale = StageResolutionScale::Quarter;
        config.initialResolutionScale = StageResolutionScale::Full;
        config.resolutionOverloadSamples = 2U;
        config.resolutionRecoverySamples = 3U;

        ImplicitQualityPolicy policy(config);
        assert(policy.resolutionScale() == StageResolutionScale::Full);
        assert(policy.effectiveWidth(1920) == 1920);
        assert(policy.effectiveHeight(1080) == 1080);

        // Step down ray steps to minimum (128 -> 112 -> 96 -> 80 -> 64 -> 48)
        while (policy.raySteps() > 48U) {
            (void)policy.observeKernelMilliseconds(15.0f);
        }
        assert(policy.raySteps() == 48U);
        assert(policy.resolutionScale() == StageResolutionScale::Full);

        // First resolution overload sample -> no resolution change yet
        assert(!policy.observeKernelMilliseconds(15.0f));
        assert(policy.resolutionScale() == StageResolutionScale::Full);

        // Second resolution overload sample -> demotes to Half resolution and re-arms raySteps
        assert(policy.observeKernelMilliseconds(15.0f));
        assert(policy.resolutionScale() == StageResolutionScale::Half);
        assert(policy.raySteps() == 128U);
        assert(policy.effectiveWidth(1920) == 960);
        assert(policy.effectiveHeight(1080) == 540);

        // Step down ray steps to minimum again at Half resolution
        while (policy.raySteps() > 48U) {
            (void)policy.observeKernelMilliseconds(15.0f);
        }
        assert(policy.raySteps() == 48U);

        // Two more overload samples -> demotes to Quarter resolution
        assert(!policy.observeKernelMilliseconds(15.0f));
        assert(policy.observeKernelMilliseconds(15.0f));
        assert(policy.resolutionScale() == StageResolutionScale::Quarter);
        assert(policy.raySteps() == 128U);
        assert(policy.effectiveWidth(1920) == 480);
        assert(policy.effectiveHeight(1080) == 270);

        // Quarter is maxResolutionScale: further overload clamps at Quarter and minimum steps
        for (int i = 0; i < 20; ++i) {
            (void)policy.observeKernelMilliseconds(15.0f);
        }
        assert(policy.resolutionScale() == StageResolutionScale::Quarter);
        assert(policy.raySteps() == 48U);

        // Now simulate sustained recovery (light load: 2.0 ms < 5.2 ms recovery threshold)
        // Step up ray steps to maximum (48 -> 64 -> ... -> 160)
        while (policy.raySteps() < 160U) {
            (void)policy.observeKernelMilliseconds(2.0f);
        }
        assert(policy.raySteps() == 160U);
        assert(policy.resolutionScale() == StageResolutionScale::Quarter);

        // Need 3 recovery samples at max ray steps to promote from Quarter -> Half
        assert(!policy.observeKernelMilliseconds(2.0f));
        assert(!policy.observeKernelMilliseconds(2.0f));
        assert(policy.observeKernelMilliseconds(2.0f));
        assert(policy.resolutionScale() == StageResolutionScale::Half);
        assert(policy.raySteps() == 128U);

        // Step up to maximum at Half resolution
        while (policy.raySteps() < 160U) {
            (void)policy.observeKernelMilliseconds(2.0f);
        }
        assert(policy.raySteps() == 160U);

        // 3 recovery samples at max ray steps to promote from Half -> Full
        assert(!policy.observeKernelMilliseconds(2.0f));
        assert(!policy.observeKernelMilliseconds(2.0f));
        assert(policy.observeKernelMilliseconds(2.0f));
        assert(policy.resolutionScale() == StageResolutionScale::Full);
        assert(policy.effectiveWidth(1920) == 1920);
        assert(policy.effectiveHeight(1080) == 1080);
    }

    // -------------------------------------------------------------------------
    // Test 3: Normalization of Malformed Configurations
    // -------------------------------------------------------------------------
    {
        ImplicitQualityConfig malformed{};
        malformed.minimumRaySteps = 100U;
        malformed.maximumRaySteps = 20U;
        malformed.initialRaySteps = 500U;
        malformed.adjustmentStep = 0U;
        malformed.targetKernelMilliseconds = -1.0f;
        malformed.overloadRatio = std::numeric_limits<float>::quiet_NaN();
        malformed.recoveryRatio = std::numeric_limits<float>::quiet_NaN();
        ImplicitQualityPolicy normalized(malformed);
        assert(normalized.config().maximumRaySteps == 100U);
        assert(normalized.raySteps() == 100U);
        assert(normalized.config().adjustmentStep == 1U);
        assert(normalized.config().targetKernelMilliseconds == 8.0f);
        assert(normalized.config().overloadRatio == 1.10f);
        assert(normalized.config().recoveryRatio == 0.65f);
    }

    std::cout << "[PASS] adaptive implicit raymarch quality policy & dynamic resolution scaling\n";
    return 0;
}
