// src/scene/asset_inspect/AutoFit.cpp — see AutoFit.h for the mental model.

#include "mgfx/scene/asset_inspect/AutoFit.h"
#include "mgfx/scene/SceneGeometryBounds.h"
#include "../SceneGeometryTraversal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>

namespace mgfx::scene::asset_inspect {

namespace {

struct LabelOverride {
    bool       skipPca       = false;
    math::quat extraRot      = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
    math::vec3 axisScale     = math::vec3(1.0f);
    float      extraScaleMul = 1.0f;
};

LabelOverride lookupOverride(std::string_view rawLabel) {
    // Tolerant match: lowercase + strip extension + substring lookup.
    std::string s(rawLabel);
    std::transform(s.begin(), s.end(), s.begin(),
                    [](unsigned char c) { return std::tolower(c); });
    if (auto dot = s.rfind('.'); dot != std::string::npos) s.resize(dot);

    LabelOverride o;
    if (s.find("archon") != std::string::npos) {
        // T-pose character — PCA picks the arm-span axis and tips the
        // model on its side. Trust the authored frame instead.
        o.skipPca = true;
    } else if (s.find("artanis") != std::string::npos
            || s.find("sc2")     != std::string::npos) {
        o.skipPca = true;
        // Source authored Z-up; rotate +90° about +X to stand up,
        // then +180° about +Y to face the camera. Combined as
        // `(faceCam * standUp)` matches the legacy combination order.
        const math::quat standUp = glm::angleAxis(glm::radians(90.0f),
                                                    math::vec3(1.0f, 0.0f, 0.0f));
        const math::quat faceCam = glm::angleAxis(glm::radians(180.0f),
                                                    math::vec3(0.0f, 1.0f, 0.0f));
        o.extraRot  = glm::normalize(faceCam * standUp);
        // USDZ packaging compressed Y to ~3.1% of frame height — restoring
        // 10× along Y produces a plausible humanoid silhouette.
        o.axisScale = math::vec3(1.0f, 10.0f, 1.0f);
    } else if (s.find("room") != std::string::npos) {
        // Rooms are definitionally wider than tall, so PCA's "longest
        // axis = up" reading would tip them sideways. Skip PCA and trust
        // the authored frame. Plus the legacy 3× multiplier so rooms
        // read clearly alongside saber-class assets in the same grid.
        o.skipPca       = true;
        o.extraScaleMul = 3.0f;
    } else if (s.find("drone1")  != std::string::npos
            || s.find("drone01") != std::string::npos) {
        // Drone1 variants over-fill their cell at 1× — half size reads
        // as the intended "small UAV".
        o.extraScaleMul = 0.5f;
    }
    return o;
}

// Anchor the online double covariance to the first point so large translations
// do not erase small mean updates. Coordinate admission and the vertex budget
// keep the scatter well within double range.
struct PrincipalAxisAccumulator {
    glm::dvec3 origin{0.0};
    glm::dvec3 mean{0.0};
    std::uint64_t count = 0;
    double c00 = 0, c01 = 0, c02 = 0, c11 = 0, c12 = 0, c22 = 0;

    void add(const glm::dvec3& position) noexcept {
        if (count == 0) origin = position;
        const glm::dvec3 local = position - origin;
        const glm::dvec3 delta = local - mean;
        ++count;
        mean += delta / static_cast<double>(count);
        const glm::dvec3 deltaAfter = local - mean;
        c00 += delta.x * deltaAfter.x; c01 += delta.x * deltaAfter.y;
        c02 += delta.x * deltaAfter.z; c11 += delta.y * deltaAfter.y;
        c12 += delta.y * deltaAfter.z; c22 += delta.z * deltaAfter.z;
    }

    [[nodiscard]] math::vec3 direction() const noexcept {
        const double largest = std::max({c00, c11, c22});
        if (!(largest > 0.0) || !std::isfinite(c00) || !std::isfinite(c11) || !std::isfinite(c22) ||
            !std::isfinite(c01) || !std::isfinite(c02) || !std::isfinite(c12))
            return math::vec3(0.0f, 1.0f, 0.0f);
        // Three basis seeds cover axes orthogonal to a single fixed seed.
        // Equal-variance ties prefer +Y. Each seed takes at most 30 steps.
        std::array<glm::dvec3, 3> vectors{glm::dvec3(0, 1, 0),
                                         glm::dvec3(1, 0, 0), glm::dvec3(0, 0, 1)};
        const auto multiply = [&](const glm::dvec3& v) noexcept {
            return glm::dvec3((c00 * v.x + c01 * v.y + c02 * v.z) / largest,
                              (c01 * v.x + c11 * v.y + c12 * v.z) / largest,
                              (c02 * v.x + c12 * v.y + c22 * v.z) / largest);
        };
        for (int i = 0; i < 30; ++i) {
            for (auto& v : vectors) {
                const glm::dvec3 next = multiply(v);
                const double length = glm::length(next);
                if (!std::isfinite(length)) return math::vec3(0.0f, 1.0f, 0.0f);
                v = length > 0.0 ? next / length : glm::dvec3(0.0);
            }
        }
        glm::dvec3 v(0.0, 1.0, 0.0);
        double best = 0.0;
        for (const auto& candidate : vectors) {
            const double value = glm::dot(candidate, multiply(candidate));
            if (!std::isfinite(value)) return math::vec3(0.0f, 1.0f, 0.0f);
            if (value > best) { best = value; v = candidate; }
        }
        if (v.y < 0.0 || (v.y == 0.0 && (v.x < 0.0 || (v.x == 0.0 && v.z < 0.0))))
            v = -v;
        return math::vec3(v);
    }
};

}  // anon namespace

const char* autoFitErrorMessage(AutoFitError error) noexcept {
    switch (error) {
        case AutoFitError::InvalidTargetHalfExtent: return "target half-extent must be finite and positive";
        case AutoFitError::EmptyGeometry: return "scene has no referenced geometry";
        case AutoFitError::CoincidentGeometry: return "all referenced geometry positions coincide";
        case AutoFitError::InvalidMeshReference: return "scene object references an invalid mesh";
        case AutoFitError::InvalidTransform: return "scene geometry has an invalid or unrepresentable transform";
        case AutoFitError::NonfinitePosition: return "scene geometry contains a nonfinite position";
        case AutoFitError::UnrepresentableBounds: return "scene geometry bounds are not representable";
        case AutoFitError::WorkLimitExceeded: return "scene geometry exceeds the transformed-vertex work limit";
        case AutoFitError::UnrepresentableFit: return "computed fit is not representable";
    }
    return "unknown auto-fit error";
}

namespace {
[[nodiscard]] AutoFitError mapBoundsError(SceneGeometryBoundsError error) noexcept {
    switch (error) {
        case SceneGeometryBoundsError::InvalidMeshReference: return AutoFitError::InvalidMeshReference;
        case SceneGeometryBoundsError::InvalidTransform: return AutoFitError::InvalidTransform;
        case SceneGeometryBoundsError::NonfinitePosition: return AutoFitError::NonfinitePosition;
        case SceneGeometryBoundsError::UnrepresentableBounds: return AutoFitError::UnrepresentableBounds;
        case SceneGeometryBoundsError::WorkLimitExceeded: return AutoFitError::WorkLimitExceeded;
    }
    return AutoFitError::UnrepresentableBounds;
}
} // namespace

std::expected<AutoFit, AutoFitError> tryComputeAutoFit(
    const Scene& s, std::string_view label, float targetHalfExtent) {
    AutoFit f;
    if (!std::isfinite(targetHalfExtent) || !(targetHalfExtent > 0.0f))
        return std::unexpected(AutoFitError::InvalidTargetHalfExtent);
    const LabelOverride ov = lookupOverride(label);
    detail::SceneGeometryBoundsAccumulator boundsAccumulator;
    PrincipalAxisAccumulator accumulator;
    const auto visited = detail::visitSceneGeometry(s, math::mat4(1), 16 * 1024 * 1024,
        [&](const detail::TransformedGeometryPoint& point) noexcept {
            boundsAccumulator.add(point);
            if (!ov.skipPca) accumulator.add(point.position);
        });
    if (!visited) return std::unexpected(mapBoundsError(visited.error()));
    if (!*visited) return std::unexpected(AutoFitError::EmptyGeometry);
    const auto bounds = boundsAccumulator.result();
    if (!bounds) return std::unexpected(mapBoundsError(bounds.error()));
    if (!*bounds) return std::unexpected(AutoFitError::EmptyGeometry);
    if (!boundsAccumulator.hasVariation()) return std::unexpected(AutoFitError::CoincidentGeometry);
    const glm::dvec3 low((*bounds)->minimum), high((*bounds)->maximum);
    const glm::dvec3 center = low + (high - low) * 0.5;
    f.meshCentre = math::vec3(center);
    const glm::dvec3 storedCenter(f.meshCentre);
    const glm::dvec3 extents = glm::max(storedCenter - low, high - storedCenter);
    const double maxHalf = std::max({extents.x, extents.y, extents.z});
    if (!(maxHalf > 0.0) || !std::isfinite(maxHalf))
        return std::unexpected(AutoFitError::UnrepresentableFit);
    const double scale = static_cast<double>(targetHalfExtent) / maxHalf;
    if (!std::isfinite(scale) || !(scale > 0.0) ||
        scale > std::numeric_limits<float>::max()) return std::unexpected(AutoFitError::UnrepresentableFit);
    f.uniformScale = static_cast<float>(scale);
    if (!std::isfinite(f.uniformScale) || !(f.uniformScale > 0.0f))
        return std::unexpected(AutoFitError::UnrepresentableFit);

    // Manual overrides. `skipPca` decides whether PCA even runs.
    const double effectiveScale = static_cast<double>(f.uniformScale) * ov.extraScaleMul;
    if (!(effectiveScale > 0.0) || effectiveScale > std::numeric_limits<float>::max() ||
        !(f.uniformScale * ov.extraScaleMul > 0.0f)) return std::unexpected(AutoFitError::UnrepresentableFit);
    for (int axis = 0; axis < 3; ++axis)
        if (effectiveScale * ov.axisScale[axis] > std::numeric_limits<float>::max())
            return std::unexpected(AutoFitError::UnrepresentableFit);
    f.extraRot      = ov.extraRot;
    f.axisScale     = ov.axisScale;
    f.extraScaleMul = ov.extraScaleMul;
    f.appliedExtraRot      = (ov.extraRot != math::quat(1.0f, 0.0f, 0.0f, 0.0f));
    f.appliedAxisScale     = (ov.axisScale != math::vec3(1.0f));
    f.appliedExtraScaleMul = (ov.extraScaleMul != 1.0f);
    f.skippedPca           = ov.skipPca;

    if (!ov.skipPca) {
        const math::vec3 pca = accumulator.direction();
        f.pcaYDot = pca.y;
        // 30° threshold: cos(30°) ≈ 0.866. Within 30° of +Y, the asset
        // was authored upright; applying a tiny correction would just
        // add jitter.
        if (pca.y < 0.866f) {
            f.uprightRot     = glm::rotation(pca, math::vec3(0.0f, 1.0f, 0.0f));
            f.appliedUpright = true;
        }
    }
    const math::mat4 matrix = autoFitMatrix(f, math::vec3(0.0f));
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(matrix[col][row])) return std::unexpected(AutoFitError::UnrepresentableFit);
    return f;
}

AutoFit computeAutoFit(const Scene& scene, std::string_view label, float targetHalfExtent) {
    const auto result = tryComputeAutoFit(scene, label, targetHalfExtent);
    return result ? *result : AutoFit{};
}

math::mat4 autoFitMatrix(const AutoFit& f, const math::vec3& cellPos) {
    // Right-to-left = innermost first. Vertex pipeline:
    //   v → recentre at origin → axisScale → uniformScale × extraScaleMul
    //     → upright rot       → extra rot  → translate to cell.
    math::mat4 M(1.0f);
    M = glm::translate(M, cellPos);
    M = glm::scale    (M, math::vec3(f.uniformScale * f.extraScaleMul));
    M = M * glm::mat4_cast(f.extraRot);
    M = M * glm::mat4_cast(f.uprightRot);
    M = glm::scale    (M, f.axisScale);
    M = glm::translate(M, -f.meshCentre);
    return M;
}

}  // namespace mgfx::scene::asset_inspect
