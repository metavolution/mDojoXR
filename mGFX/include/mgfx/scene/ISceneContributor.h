#pragma once
//
// mgfx/scene/ISceneContributor.h — Dynamic procedural scene contributor interface.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// An `ISceneContributor` provides dynamic geometry, instances, bounding volumes,
// and per-instance motion velocity vectors directly into mGFX's scene graph.
// It decouples procedural generators (such as 3dEpiSculpTMorph) from the
// Vulkan renderer while enabling participation in:
//   * Hierarchical Z-Buffer (HZB) GPU occlusion culling via group bounding spheres
//   * Cascaded directional shadow map casting
//   * Temporal Anti-Aliasing (TAA) velocity vector stream integration
// ───────────────────────────────────────────────────────────────────────────

#include <span>
#include <string_view>
#include <vector>
#include <cstdint>

#include "mgfx/math/Types.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::scene {

class ISceneContributor {
public:
    virtual ~ISceneContributor() = default;

    // Human-readable identifier for diagnostics and boundary logging
    [[nodiscard]] virtual std::string_view contributorName() const noexcept = 0;

    // Indicates whether this contributor has renderable geometry in the current frame
    [[nodiscard]] virtual bool isContributorActive() const noexcept = 0;

    // Dynamic bounding volumes in group/world space for HZB occlusion culling
    [[nodiscard]] virtual math::BoundingSphere boundingSphere() const noexcept = 0;
    virtual void getBoundingAABB(math::vec3& outMin, math::vec3& outMax) const noexcept = 0;

    // Appends procedural draw objects and instance transforms to the target Scene.
    // Appended embedded:// sources transfer their cleanup obligation to the
    // target; unrelated scenes must not still need acquisition through those URIs.
    // Keep sources not yet appended under local cleanup if contribution throws.
    virtual void contribute(Scene& scene, const math::mat4& rootTransform = math::mat4(1.0f)) = 0;

    // Per-instance motion velocity vectors for Temporal Anti-Aliasing (TAA)
    [[nodiscard]] virtual std::span<const math::vec3> instanceVelocities() const noexcept = 0;
};

} // namespace mgfx::scene
