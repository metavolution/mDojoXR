#include "mgfx/procedural2B/environment/EcologicalFieldSet.h"

#include <algorithm>
#include <cmath>

#include "mgfx/procedural2B/math/ScalarField2D.h"

namespace mgfx::procedural2B::environment {

namespace {

float smoothstep01(float e0, float e1, float x) noexcept {
    if (e1 <= e0) return x >= e1 ? 1.0f : 0.0f;
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

EcologicalFieldSet::EcologicalFieldSet(const EcologicalFieldConfig& cfg,
                                       const SeedTree& seed,
                                       const ISpatialKeepoutField* keepout) noexcept
    : m_cfg(cfg),
      m_elevSeed(static_cast<std::uint32_t>(seed.child("elev").key())),
      m_moistSeed(static_cast<std::uint32_t>(seed.child("moist").key())),
      m_dappleSeed(static_cast<std::uint32_t>(seed.child("dapple").key())),
      m_keepout(keepout) {}

float EcologicalFieldSet::clearingOpenness(const math::vec2& xz) const noexcept {
    const math::vec2 rel = xz - m_cfg.clearingCenterXZ;
    const float warp = 1.15f * math2B::fbm2D(xz * 0.11f, 3u, m_elevSeed ^ 0x7711u).value;
    const float r = glm::length(rel) + warp;
    float open = 1.0f - smoothstep01(m_cfg.clearingInnerRadius, m_cfg.clearingOuterRadius, r);

    if (m_keepout != nullptr) {
        const float clr = m_keepout->signedClearance({xz.x, m_cfg.baseFloorY + 0.4f, xz.y});
        const float keepOpen = 1.0f - smoothstep01(0.0f, 1.8f, clr);
        open = std::max(open, keepOpen);
    }
    return std::clamp(open, 0.0f, 1.0f);
}

float EcologicalFieldSet::terrainElevation(const math::vec2& xz) const noexcept {
    const float open = clearingOpenness(xz);
    const float forestWeight = 1.0f - open;
    const auto hills = math2B::domainWarpedFbm2D(xz * 0.095f, 0.35f, 4u, m_elevSeed);
    const float microUndulation = 0.035f * math2B::fbm2D(xz * 0.45f, 2u, m_moistSeed).value;

    // Inside the central keepout/glade (`open -> 1`), elevation stays level at `baseFloorY`
    // so XR movement/footing is rock-steady; outside, natural mossy valley berms rise smoothly!
    const float berm = m_cfg.valleyRiseHeight * forestWeight * forestWeight *
                       (0.55f + 0.45f * hills.value);
    return m_cfg.baseFloorY + berm + microUndulation * forestWeight;
}

math::vec3 EcologicalFieldSet::terrainNormal(const math::vec2& xz) const noexcept {
    constexpr float h = 0.12f;
    const float dx = (terrainElevation({xz.x + h, xz.y}) - terrainElevation({xz.x - h, xz.y})) / (2.0f * h);
    const float dz = (terrainElevation({xz.x, xz.y + h}) - terrainElevation({xz.x, xz.y - h})) / (2.0f * h);
    return glm::normalize(math::vec3(-dx, 1.0f, -dz));
}

float EcologicalFieldSet::soilMoisture(const math::vec2& xz) const noexcept {
    const float open = clearingOpenness(xz);
    const float n = 0.5f + 0.5f * math2B::domainWarpedFbm2D(xz * 0.18f, 0.4f, 3u, m_moistSeed).value;
    // Dew & shade moisture peaks around the glade-to-canopy ecotone ring:
    const float ecotone = 4.0f * open * (1.0f - open);
    return std::clamp(0.32f + 0.42f * n + 0.26f * ecotone, 0.0f, 1.0f);
}

float EcologicalFieldSet::canopyTransmittance(const math::vec2& xz) const noexcept {
    const float open = clearingOpenness(xz);
    const float dapple = 0.5f + 0.5f * math2B::fbm2D(xz * 0.55f, 3u, m_dappleSeed).value;
    return std::clamp(glm::mix(0.14f + 0.28f * dapple, 0.98f, open), 0.05f, 1.0f);
}

} // namespace mgfx::procedural2B::environment
