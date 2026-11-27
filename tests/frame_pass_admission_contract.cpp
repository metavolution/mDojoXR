// Truth-table contract for the final optional-pass admission boundary.

#include <cstdint>
#include <iostream>

#include "mgfx/FramePassAdmissionPolicy.h"

namespace {

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

bool checkShadowDemandTransitions() {
    mgfx::FramePassAdmissionInput input{
        .cascadedShadowsOwned = true,
        .shadowPipelinesAvailable = true,
        .hasTranslucentDraws = true,
        .translucentPipelinesAvailable = true,
        .opaqueSceneCaptureOwned = true,
        .refractionRuntimeResourcesAvailable = true,
    };
    bool ok = true;
    const auto check = [&](bool shadows, const char* message) {
        const auto actual = mgfx::resolveFramePassAdmission(input);
        return require(actual.shadowsEnabled == shadows, message) &&
               require(actual.translucentEnabled && actual.refractionEnabled,
                       "shadow demand changed unrelated pass admission");
    };

    ok &= check(false, "empty cascade-only frame enabled shadow raster");
    input.hasShadowCasters = true;
    ok &= check(true, "returning casters did not restore shadow raster");
    input.hasShadowCasters = false;
    ok &= check(false, "empty frame retained previous caster demand");
    input.shadowAtlasOwned = true;
    ok &= check(true, "atlas consumers lost shadow production without casters");
    input.shadowPipelinesAvailable = false;
    ok &= check(false, "atlas demand bypassed missing shadow pipelines");
    input.shadowPipelinesAvailable = true;
    input.cascadedShadowsOwned = false;
    ok &= check(false, "atlas demand bypassed missing cascade ownership");
    return ok;
}

}  // namespace

int main() {
    bool ok = true;

    // Exhaustively cover independent ownership, demand, and readiness facts.
    // Low four bits: cascade ownership, pipelines, casters, atlas ownership.
    // Independent specification: only ready, owned cascades with at least one
    // consumer-demand source may raster. The no-demand row is always false.
    constexpr bool shadowAdmission[16] = {
        false, false, false, false,  // No casters or atlas.
        false, false, false, true,   // Casters only.
        false, false, false, true,   // Atlas only.
        false, false, false, true,   // Casters and atlas.
    };
    // High four bits: translucent draws, translucent pipelines, opaque capture
    // ownership, capture resources. Cover all 256 combinations independently.
    for (std::uint32_t bits = 0; bits < 256; ++bits) {
        const mgfx::FramePassAdmissionInput input{
            .cascadedShadowsOwned = (bits & (1u << 0u)) != 0u,
            .shadowPipelinesAvailable = (bits & (1u << 1u)) != 0u,
            .hasShadowCasters = (bits & (1u << 2u)) != 0u,
            .shadowAtlasOwned = (bits & (1u << 3u)) != 0u,
            .hasTranslucentDraws = (bits & (1u << 4u)) != 0u,
            .translucentPipelinesAvailable = (bits & (1u << 5u)) != 0u,
            .opaqueSceneCaptureOwned = (bits & (1u << 6u)) != 0u,
            .refractionRuntimeResourcesAvailable = (bits & (1u << 7u)) != 0u,
        };
        const mgfx::FramePassAdmission actual = mgfx::resolveFramePassAdmission(input);
        const bool expectedShadows = shadowAdmission[bits & 15u];
        const bool expectedTranslucency = input.hasTranslucentDraws &&
                                          input.translucentPipelinesAvailable;
        const bool expectedRefraction = expectedTranslucency &&
                                        input.opaqueSceneCaptureOwned &&
                                        input.refractionRuntimeResourcesAvailable;
        ok &= require(actual.shadowsEnabled == expectedShadows,
                      "shadow admission did not fail closed");
        ok &= require(actual.translucentEnabled == expectedTranslucency,
                      "translucent admission did not require demand and pipelines");
        ok &= require(actual.refractionEnabled == expectedRefraction,
                      "refraction admission did not require every prerequisite");
    }

    ok &= checkShadowDemandTransitions();
    if (!ok) return 1;
    std::cout << "frame pass admission contract: OK\n";
    return 0;
}
