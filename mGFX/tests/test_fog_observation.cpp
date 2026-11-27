#include "mgfx/FogObservation.h"
#include "mgfx/SceneOptionalPassPolicy.h"

#include <iostream>
#include <limits>

int main() {
    using namespace mgfx;
    int failures = 0;
    const auto check = [&](bool ok, const char* message) {
        if (!ok) { std::cerr << message << '\n'; ++failures; }
    };
    // Independent requests, availability and contribution must agree before
    // scheduling a producer. In particular froxel-only requests are useful.
    for (const bool analytical : {false, true}) {
        for (const bool froxel : {false, true}) {
            for (const bool available : {false, true}) {
                const auto plan = resolveFogObservation(analytical, froxel, 0.4f, 0.02f, available);
                const auto requested = froxel ? FogMode::Froxel
                    : analytical ? FogMode::Analytical : FogMode::Disabled;
                check(plan.requested == requested, "Requested mode changed with availability");
                check(plan.needsFroxel() == (froxel && available), "Wrong compute demand");
                if (froxel && !available)
                    check(plan.effective == FogMode::Analytical, "Missing producer lost fallback");
                if (!froxel && !analytical)
                    check(plan.effective == FogMode::Disabled && plan.strength == 0.0f,
                          "Disabled request contributes");
            }
        }
    }
    for (float strength : {0.0f, -1.0f, std::numeric_limits<float>::infinity(),
                           -std::numeric_limits<float>::infinity(),
                           std::numeric_limits<float>::quiet_NaN()}) {
        const auto plan = resolveFogObservation(true, true, strength, 0.02f, true);
        check(plan.requested == FogMode::Froxel && plan.effective == FogMode::Disabled &&
              plan.strength == 0.0f && !plan.needsFroxel(), "Invalid/zero work was admitted");
    }
    for (float density : {0.0f, -1.0f, std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()}) {
        for (const bool froxel : {false, true}) {
            for (const bool available : {false, true}) {
                const auto plan = resolveFogObservation(true, froxel, 0.4f, density, available);
                check(plan.requested == (froxel ? FogMode::Froxel : FogMode::Analytical) &&
                      plan.effective == FogMode::Disabled && plan.strength == 0.0f &&
                      !plan.needsFroxel(),
                      "Invalid/zero density must not admit producer or fallback");
            }
        }
    }
    check(resolveFogObservation(false, true, 4.0f, 0.02f, true).strength == 1.0f,
          "Strength must match the shader's bounded contribution");
    RenderQuality quality{};
    quality.volumetricLightingEnabled = false;
    quality.clusteredVolumetricFogEnabled = true;
    check(resolveSceneOptionalPassPlan(quality).clusteredVolumetricFog,
          "Independent froxel construction request is dormant");
    quality.clusteredVolumetricFogEnabled = false;
    check(!resolveSceneOptionalPassPlan(quality).clusteredVolumetricFog,
          "Unrequested producer owns capacity");

    const FogVolumeIdentity published{1, 0, 7, 99};
    check(published.matches(published), "Current publication rejected");
    for (const auto other : {FogVolumeIdentity{0, 0, 7, 99}, {1, 1, 7, 99},
                             {1, 0, 8, 99}, {1, 0, 7, 100}, {1, 0, 0, 99},
                             {1, 0, 7, 0}})
        check(!published.matches(other), "Foreign/stale native slot publication admitted");
    check(!FogVolumeIdentity{}.matches({}), "Empty publication is not evidence");
    check(FogClusterDomain{0.35f, 240.0f}.valid(), "Camera-specific cluster range rejected");
    for (const auto domain : {FogClusterDomain{0.0f, 100.0f}, {1.0f, 1.0f},
                              {2.0f, 1.0f}, {0.1f, std::numeric_limits<float>::infinity()},
                              {std::numeric_limits<float>::quiet_NaN(), 100.0f}})
        check(!domain.valid(), "Invalid cluster range admitted");
    if (failures) return 1;
    std::cout << "Fog observation admission/publication contracts PASS\n";
}
