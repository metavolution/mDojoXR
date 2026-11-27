#pragma once

#include "mgfx/PresentationExtentPolicy.h"
#include "mgfx/math/Types.h"
#include "mgfx/pbr/CameraSnapshot.h"

#include <array>
#include <cstdint>
#include <optional>

namespace mgfx {

// Selected observation values, prepared before draw collection. These carry no
// native resources and do not advance simulation or accepted temporal history.
struct FrameView {
    math::vec3 eye{0.0f};
    math::mat4 view{1.0f};
    math::mat4 unjitteredProjection{1.0f};
    math::mat4 projection{1.0f}; // Exact raster projection, including TAA jitter.
    math::mat4 viewProjection{1.0f};
    math::mat4 inverseViewProjection{1.0f};
    math::vec2 jitter{0.0f};
    PresentationExtent sceneExtent{};
    PresentationExtent outputExtent{};
    float nearPlane = 0.1f;
    float farPlane = 100.0f;
};

// A host-declared, complete finite envelope of all potential directional
// shadow casters for the frozen frame. Missing or invalid values make no
// coverage promise; the renderer retains its existing finite fallback.
struct FrameShadowCasterBounds {
    math::vec3 minimum{};
    math::vec3 maximum{};
};

// One value-owned candidate supplies both derivative coverage and raster UBOs.
// casterBounds encloses the finite volumes of these packed cascade matrices;
// it does not describe infinite directional-light reach or the local-light atlas.
struct FrameShadowCascades {
    math::vec3 splits{0.0f};
    std::array<math::mat4, pbr::kNumShadowCascades> matrices{};
    math::BoundingSphere casterBounds{};
    // Covers the host-declared finite caster envelope for the fitted receiver
    // views, not an assertion of visible shadows or quality.
    bool completeCasterCoverage = false;
};

struct FrameViews {
    PresentationLayout layout = PresentationLayout::DesktopMono;
    std::uint32_t count = 0; // Zero when XR tracking cannot supply a scene family.
    std::array<FrameView, kMaxPresentationViews> views{};
    std::optional<FrameShadowCasterBounds> directionalCasterBounds;
    std::optional<float> planarReflectionPlane;
    float planarReflectionScale = 0.25f;
    std::optional<FrameShadowCascades> shadows;
    std::uint64_t targetGeneration = 0;
    // Provisional render identity; queue acceptance is still a separate fact.
    std::uint64_t renderSequence = 0;
    std::uint64_t recordingAttempt = 0;
};

} // namespace mgfx
