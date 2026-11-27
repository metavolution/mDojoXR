#pragma once

// Phase P6.3a — Continuous Ecological Scalar Field Set (`EcologicalFieldSet`)
// for `ForestLichtungWorld` (`mgfx_proc2B_worlds`).
//
// Models a forest clearing (*Waldlichtung*) from first ecological principles
// rather than hardcoded ring lists:
//   - `clearingOpenness(xz)` in [0, 1] (1 inside sun-lit glade & gameplay keepout,
//     smoothly falling to 0 under deep perimeter forest canopy)
//   - `terrainElevation(xz)` + `terrainNormal(xz)` (flat meditative glade floor
//     rising smoothly into organic root-mounded valley berms)
//   - `soilMoisture(xz)` in [0, 1] (governs moss, ferns, and mycelium density)
//   - `canopyTransmittance(xz)` in [0, 1] (dappled sunbeams vs deep forest shade)

#include <cstdint>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"

namespace mgfx::procedural2B::environment {

struct EcologicalFieldConfig {
    math::vec2 clearingCenterXZ{0.0f, -2.0f};
    float clearingInnerRadius = 6.2f;
    float clearingOuterRadius = 11.5f;
    float baseFloorY = 0.0f;
    float valleyRiseHeight = 2.15f;
};

class EcologicalFieldSet {
public:
    EcologicalFieldSet(const EcologicalFieldConfig& cfg,
                       const SeedTree& seed,
                       const ISpatialKeepoutField* keepout = nullptr) noexcept;

    [[nodiscard]] float clearingOpenness(const math::vec2& xz) const noexcept;
    [[nodiscard]] float terrainElevation(const math::vec2& xz) const noexcept;
    [[nodiscard]] math::vec3 terrainNormal(const math::vec2& xz) const noexcept;
    [[nodiscard]] float soilMoisture(const math::vec2& xz) const noexcept;
    [[nodiscard]] float canopyTransmittance(const math::vec2& xz) const noexcept;

private:
    EcologicalFieldConfig m_cfg{};
    std::uint32_t m_elevSeed = 0x2BF01u;
    std::uint32_t m_moistSeed = 0x2BF02u;
    std::uint32_t m_dappleSeed = 0x2BF03u;
    const ISpatialKeepoutField* m_keepout = nullptr;
};

} // namespace mgfx::procedural2B::environment
