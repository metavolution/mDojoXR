#pragma once

#include "mgfx/math/Types.h"

#include <cstddef>
#include <expected>
#include <optional>

namespace mgfx::scene {

struct Scene;

enum class SceneGeometryBoundsError {
    InvalidMeshReference,
    InvalidTransform,
    NonfinitePosition,
    UnrepresentableBounds,
    WorkLimitExceeded,
};

struct SceneGeometryBounds {
    math::vec3 minimum{};
    math::vec3 maximum{};

    // Includes every AABB corner after center rounding. Invalid bounds or an
    // unrepresentable radius return the absorbing infinite-radius sphere.
    [[nodiscard]] math::BoundingSphere boundingSphere() const noexcept;
};

// Cold bounds for referenced, undeformed CPU positions using evaluated object
// transforms. Rich instance models take precedence over legacy transforms.
// Composition follows static adoption: placement * (object * instance), or
// placement * object when there is no instance model.
// Empty scenes/meshes contribute nothing; placement and each referenced object
// transform are still validated, but empty meshes do not inspect instances.
// This is not a GPU culling certificate for skinning, morphs, wind or shader
// deformation. Transformed-vertex work is capped by maxTransformedVertices;
// preflight also scans the object list. Unindexed source vertices contribute.
// Errors return no partial bounds; successful empty geometry returns nullopt.
[[nodiscard]] std::expected<std::optional<SceneGeometryBounds>, SceneGeometryBoundsError>
measureSceneGeometryBounds(const Scene& scene, const math::mat4& placement = math::mat4(1),
    std::size_t maxTransformedVertices = 16 * 1024 * 1024) noexcept;

} // namespace mgfx::scene
