#pragma once

// Host-decoupled 3D spatial keepout & flat-footing contract for `mgfx::procedural2B`.
//
// Why this lives inside `mGFX`:
//   Generic Procedural 2B worlds (`ZenBotanicalDojoWorld`, `BioCyberTempleWorld`,
//   `RetroHangarTempleWorld`, `ForestLichtungWorld`) can be instantiated directly
//   by standalone `mGFX` demos (passing `EmptyKeepoutField` or a custom camera
//   walkway box) OR by `mDojoXR` (`Room03B` passing its active VR combat/training
//   arena envelope at `kDojoDeckY`) without `mGFX` ever importing `mDojoXR` types!

#include <algorithm>
#include <cmath>

#include "mgfx/math/Types.h"

namespace mgfx::procedural2B {

class ISpatialKeepoutField {
public:
    virtual ~ISpatialKeepoutField() = default;

    // Signed 3D distance to the protected interaction/player volume:
    //   < 0.0f : strictly inside protected volume (no solid props/pillars/stones!)
    //   >= 0.0f: clearance in meters outside the protected volume.
    [[nodiscard]] virtual float signedClearance(const math::vec3& worldPos) const noexcept = 0;

    // Reference elevation Y of the primary walkable deck plane (0.0f by default).
    [[nodiscard]] virtual float deckElevationY() const noexcept { return 0.0f; }

    // True if `(x, z)` must remain a level walkable deck surface (preventing
    // sunken Kare-sansui basins or raised steps inside player movement space).
    [[nodiscard]] virtual bool isFlatFootingZone(const math::vec2& worldXZ) const noexcept = 0;

    [[nodiscard]] bool admitsObstacle(const math::vec3& center, float radius,
                                      float extraMargin = 0.05f) const noexcept {
        return signedClearance(center) >= (radius + extraMargin);
    }
};

class EmptyKeepoutField final : public ISpatialKeepoutField {
public:
    explicit constexpr EmptyKeepoutField(float deckY = 0.0f) noexcept : m_deckY(deckY) {}

    [[nodiscard]] float signedClearance(const math::vec3&) const noexcept override {
        return 1000.0f;
    }
    [[nodiscard]] float deckElevationY() const noexcept override { return m_deckY; }
    [[nodiscard]] bool isFlatFootingZone(const math::vec2&) const noexcept override {
        return false;
    }

private:
    float m_deckY = 0.0f;
};

// Axis-aligned 3D arena keepout box + flat-footing XZ rectangle (ideal for VR
// training decks, walkways, and sanctuary meditation mats).
class BoxDeckKeepoutField final : public ISpatialKeepoutField {
public:
    BoxDeckKeepoutField(math::vec3 boxCenter = {0.0f, 1.35f, -1.0f},
                        math::vec3 boxHalfExtents = {2.6f, 1.65f, 3.2f},
                        float deckY = 0.0f,
                        float flatFootingPaddingXZ = 0.45f) noexcept
        : m_center(boxCenter),
          m_halfExtents(glm::max(boxHalfExtents, math::vec3(0.05f))),
          m_deckY(deckY),
          m_footingPad(std::max(0.0f, flatFootingPaddingXZ)) {}

    [[nodiscard]] float signedClearance(const math::vec3& worldPos) const noexcept override {
        const math::vec3 q = glm::abs(worldPos - m_center) - m_halfExtents;
        const math::vec3 outside = glm::max(q, math::vec3(0.0f));
        const float inside = std::min(std::max(q.x, std::max(q.y, q.z)), 0.0f);
        return glm::length(outside) + inside;
    }

    [[nodiscard]] float deckElevationY() const noexcept override { return m_deckY; }

    [[nodiscard]] bool isFlatFootingZone(const math::vec2& worldXZ) const noexcept override {
        const float dx = std::abs(worldXZ.x - m_center.x) - (m_halfExtents.x + m_footingPad);
        const float dz = std::abs(worldXZ.y - m_center.z) - (m_halfExtents.z + m_footingPad);
        return dx <= 0.0f && dz <= 0.0f;
    }

    [[nodiscard]] const math::vec3& center() const noexcept { return m_center; }
    [[nodiscard]] const math::vec3& halfExtents() const noexcept { return m_halfExtents; }

private:
    math::vec3 m_center;
    math::vec3 m_halfExtents;
    float m_deckY = 0.0f;
    float m_footingPad = 0.45f;
};

} // namespace mgfx::procedural2B
