#pragma once
#include <cstdint>

namespace mgfx {

struct ShadowPassConfig {
    bool shadowsEnabled = true;
    std::uint32_t framesInFlight = 2;
    std::uint32_t shadowMapSize = 2048;
    std::uint32_t shadowCascadeCount = 3;
    float shadowOrthoHalfExtent = 6.0f;
    float shadowZNear = 0.1f;
    float shadowZFar = 30.0f;
    float shadowCameraDistance = 12.0f;
    std::uint32_t shadowAtlasSize = 2048;

    // Reserved controls for adaptive distant-cascade interleaving. Currently
    // ignored: every admitted cascade refreshes for each rendered frame. Reuse
    // requires stable caster/content identity and graph ownership of held image
    // state, as well as accepted-submission settlement and invalidation.
    bool interleaveDistantCascades = true;
    float distantCascadeMaxEyeTranslationMeters = 0.45f;
    float distantCascadeMaxForwardAngleCos = 0.9962f; // ~5 degrees
    float distantCascadeMaxLightDirCos = 0.99985f;    // ~1 degree
    bool rigid32ShadowsEnabled = true;
};

} // namespace mgfx
