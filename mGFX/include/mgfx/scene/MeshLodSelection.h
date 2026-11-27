#pragma once

#include "mgfx/FrameViews.h"
#include "mgfx/math/Bounds.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace mgfx::scene {

// Transition i selects level i+1 at this distance from the conservative
// sphere surface. Meshes and their bounds remain owned by the caller.
struct MeshLodPolicy {
    std::span<const float> coarsenDistances;
    float hysteresisFraction = 0.0f;
};

[[nodiscard]] inline bool validMeshLodPolicy(const MeshLodPolicy& policy) noexcept {
    if (!std::isfinite(policy.hysteresisFraction) || policy.hysteresisFraction < 0.0f ||
        policy.hysteresisFraction >= 1.0f) return false;
    float previous = 0.0f;
    for (float threshold : policy.coarsenDistances) {
        if (!std::isfinite(threshold) || threshold <= previous) return false;
        previous = threshold;
    }
    return true;
}

// Returns a recording candidate only. The host supplies the previous accepted
// level and must separately settle the candidate after actual queue acceptance.
// The finest demand across all actual eyes wins. Invalid policy, view data or
// bounds, and a sphere touching an eye's near plane, select level zero.
[[nodiscard]] inline std::size_t selectMeshLod(
    const MeshLodPolicy& policy, const math::BoundingSphere& worldBounds,
    const FrameViews& family, std::optional<std::size_t> previousAccepted = {}) noexcept {
    if (!validMeshLodPolicy(policy) || family.count == 0 ||
        family.count > family.views.size() ||
        !std::isfinite(worldBounds.center.x) || !std::isfinite(worldBounds.center.y) ||
        !std::isfinite(worldBounds.center.z) || !std::isfinite(worldBounds.radius) ||
        worldBounds.radius < 0.0f ||
        (previousAccepted && *previousAccepted > policy.coarsenDistances.size())) return 0;

    std::size_t finest = policy.coarsenDistances.size();
    for (std::uint32_t i = 0; i < family.count; ++i) {
        const auto& view = family.views[i];
        if (!std::isfinite(view.eye.x) || !std::isfinite(view.eye.y) ||
            !std::isfinite(view.eye.z) || !std::isfinite(view.nearPlane) || view.nearPlane <= 0.0f)
            return 0;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!std::isfinite(view.view[c][r])) return 0;
        // A view matrix's third row is the camera's backward unit axis.
        const double fx = -double(view.view[0][2]);
        const double fy = -double(view.view[1][2]);
        const double fz = -double(view.view[2][2]);
        const double norm = std::sqrt(fx * fx + fy * fy + fz * fz);
        if (!std::isfinite(norm) || std::abs(norm - 1.0) > 0.001) return 0;
        const double expectedOffset = fx * view.eye.x + fy * view.eye.y + fz * view.eye.z;
        if (std::abs(double(view.view[3][2]) - expectedOffset) >
            1e-4 * (1.0 + std::abs(expectedOffset)) ||
            std::abs(view.view[0][3]) > 1e-5f || std::abs(view.view[1][3]) > 1e-5f ||
            std::abs(view.view[2][3]) > 1e-5f || std::abs(view.view[3][3] - 1.0f) > 1e-5f)
            return 0;
        const double dx = double(worldBounds.center.x) - double(view.eye.x);
        const double dy = double(worldBounds.center.y) - double(view.eye.y);
        const double dz = double(worldBounds.center.z) - double(view.eye.z);
        const double forwardDepth = (dx * fx + dy * fy + dz * fz) / norm;
        const double nearLimit = double(view.nearPlane) + double(worldBounds.radius);
        if (forwardDepth <= nearLimit + 1e-6 * (1.0 + std::abs(forwardDepth))) return 0;
        const double distance = std::max(0.0, std::sqrt(dx * dx + dy * dy + dz * dz) -
                                               double(worldBounds.radius));
        std::size_t raw = 0;
        while (raw < policy.coarsenDistances.size() && distance >= policy.coarsenDistances[raw]) ++raw;
        std::size_t level = previousAccepted.value_or(raw);
        const double hysteresis = policy.hysteresisFraction;
        if (raw > level) {
            while (level < raw && distance >= double(policy.coarsenDistances[level]) * (1.0 + hysteresis))
                ++level;
        } else if (raw < level) {
            while (level > raw && distance < double(policy.coarsenDistances[level - 1]) * (1.0 - hysteresis))
                --level;
        }
        finest = std::min(finest, level);
    }
    return finest;
}

// ── Screen-relative selection ───────────────────────────────────────────────
// Relative height h is the projected bounding sphere's vertical span divided
// by view height, for a rigid view and canonical perspective projection.
// Transition i selects level i+1 once h * lodBias falls below
// coarsenScreenHeights[i]; thresholds are strictly descending and positive.
// lodBias > 1 keeps detail longer (a quality-tier knob, e.g. PCVR 1.5,
// Quest 0.75). The measurement accounts for FOV, zoom and each eye's view.
struct MeshLodScreenPolicy {
    std::span<const float> coarsenScreenHeights;
    float hysteresisFraction = 0.0f;
    float lodBias = 1.0f;
};

[[nodiscard]] inline bool validMeshLodScreenPolicy(const MeshLodScreenPolicy& policy) noexcept {
    if (!std::isfinite(policy.hysteresisFraction) || policy.hysteresisFraction < 0.0f ||
        policy.hysteresisFraction >= 1.0f || !std::isfinite(policy.lodBias) || policy.lodBias <= 0.0f)
        return false;
    float previous = std::numeric_limits<float>::infinity();
    for (float threshold : policy.coarsenScreenHeights) {
        if (!std::isfinite(threshold) || threshold <= 0.0f || threshold >= previous) return false;
        previous = threshold;
    }
    return true;
}

// Same contract as selectMeshLod: a recording candidate only; finest demand
// across actual eyes wins; invalid inputs or near-plane contact select zero.
[[nodiscard]] inline std::size_t selectMeshLodByScreenHeight(
    const MeshLodScreenPolicy& policy, const math::BoundingSphere& worldBounds,
    const FrameViews& family, std::optional<std::size_t> previousAccepted = {}) noexcept {
    if (!validMeshLodScreenPolicy(policy) || family.count == 0 ||
        family.count > family.views.size() ||
        !std::isfinite(worldBounds.center.x) || !std::isfinite(worldBounds.center.y) ||
        !std::isfinite(worldBounds.center.z) || !std::isfinite(worldBounds.radius) ||
        worldBounds.radius < 0.0f ||
        (previousAccepted && *previousAccepted > policy.coarsenScreenHeights.size())) return 0;

    const auto& thresholds = policy.coarsenScreenHeights;
    std::size_t finest = thresholds.size();
    for (std::uint32_t i = 0; i < family.count; ++i) {
        const auto& view = family.views[i];
        if (!std::isfinite(view.eye.x) || !std::isfinite(view.eye.y) ||
            !std::isfinite(view.eye.z) || !std::isfinite(view.nearPlane) || view.nearPlane <= 0.0f)
            return 0;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!std::isfinite(view.view[c][r]) || !std::isfinite(view.unjitteredProjection[c][r]))
                    return 0;
        // A rigid camera preserves the world sphere's radius in view space.
        const auto& v = view.view;
        if (std::abs(v[0][3]) > 1e-5f || std::abs(v[1][3]) > 1e-5f ||
            std::abs(v[2][3]) > 1e-5f || std::abs(v[3][3] - 1.0f) > 1e-5f)
            return 0;
        for (int row = 0; row < 3; ++row) {
            for (int other = row; other < 3; ++other) {
                double dot = 0.0;
                for (int c = 0; c < 3; ++c) dot += double(v[c][row]) * double(v[c][other]);
                if (std::abs(dot - (row == other ? 1.0 : 0.0)) > 0.001) return 0;
            }
            const double expected = -(double(v[0][row]) * double(view.eye.x) +
                                      double(v[1][row]) * double(view.eye.y) +
                                      double(v[2][row]) * double(view.eye.z));
            if (std::abs(double(v[3][row]) - expected) > 1e-4 * (1.0 + std::abs(expected)))
                return 0;
        }
        const double determinant =
            double(v[0][0]) * (double(v[1][1]) * v[2][2] - double(v[2][1]) * v[1][2]) -
            double(v[1][0]) * (double(v[0][1]) * v[2][2] - double(v[2][1]) * v[0][2]) +
            double(v[2][0]) * (double(v[0][1]) * v[1][2] - double(v[1][1]) * v[0][2]);
        if (determinant <= 0.0) return 0;

        // Accept the canonical perspective shape, including XR frustum offsets.
        const auto& p = view.unjitteredProjection;
        if (!(p[0][0] > 0.0f) || p[1][1] == 0.0f ||
            p[0][1] != 0.0f || p[0][2] != 0.0f || p[0][3] != 0.0f ||
            p[1][0] != 0.0f || p[1][2] != 0.0f || p[1][3] != 0.0f ||
            p[3][0] != 0.0f || p[3][1] != 0.0f || p[3][3] != 0.0f || p[2][3] != -1.0f)
            return 0;
        const double a = double(p[2][2]);
        const double b = double(p[3][2]);
        // At positive forward depth z, NDC depth is -a + b/z. Recover the
        // near clip at NDC zero (forward-Z) or one (reverse-Z).
        double projectionNear = 0.0;
        if (a <= -1.0 && b < 0.0) projectionNear = b / a;
        else if (a >= 0.0 && b > 0.0) projectionNear = b / (1.0 + a);
        else return 0;
        if (!std::isfinite(projectionNear) || !(projectionNear > 0.0) ||
            std::abs(projectionNear - double(view.nearPlane)) >
                1e-4 * std::max(projectionNear, double(view.nearPlane)))
            return 0;

        const double x = double(worldBounds.center.x);
        const double y = double(worldBounds.center.y);
        const double z = double(worldBounds.center.z);
        const double vertical = double(v[0][1]) * x + double(v[1][1]) * y +
                                double(v[2][1]) * z + double(v[3][1]);
        const double depth = -(double(v[0][2]) * x + double(v[1][2]) * y +
                               double(v[2][2]) * z + double(v[3][2]));
        const double radius = double(worldBounds.radius);
        const double nearLimit = std::max(projectionNear, double(view.nearPlane)) + radius;
        if (depth <= nearLimit + 1e-6 * (1.0 + std::abs(depth))) return 0;
        const double denominator = (depth - radius) * (depth + radius);
        if (!std::isfinite(denominator) || !(denominator > 0.0)) return 0;
        // The two tangents give this vertical span; the off-center projection
        // offset shifts both tangents equally and therefore cancels.
        const double height = std::abs(double(p[1][1])) * radius *
                              std::hypot(vertical, std::sqrt(denominator)) / denominator *
                              double(policy.lodBias);
        if (!std::isfinite(height)) return 0;

        std::size_t raw = 0;
        while (raw < thresholds.size() && height < thresholds[raw]) ++raw;
        std::size_t level = previousAccepted.value_or(raw);
        const double hysteresis = policy.hysteresisFraction;
        if (raw > level) {
            while (level < raw && height < double(thresholds[level]) * (1.0 - hysteresis)) ++level;
        } else if (raw < level) {
            while (level > raw && height >= double(thresholds[level - 1]) * (1.0 + hysteresis)) --level;
        }
        finest = std::min(finest, level);
    }
    return finest;
}

// Derive screen-height transitions from per-level approximate geometric error
// (relative to the bounding radius, levels 1..N as from simplifyMeshIndices).
// Level i+1 becomes eligible once its error projects to <= pixelError pixels on
// a viewportHeightPixels target: px = e * h * H / 2  =>  h <= 2 * px / (e * H).
// Output is clamped to finite [minHeight, maxHeight] and strictly descending.
// May return fewer transitions than input errors when no smaller float fits.
[[nodiscard]] inline std::vector<float> screenHeightsForPixelError(
    std::span<const float> levelRelativeErrors, float pixelError, float viewportHeightPixels,
    float minHeight = 0.002f, float maxHeight = 4.0f) {
    std::vector<float> heights;
    if (!std::isfinite(pixelError) || pixelError <= 0.0f || !std::isfinite(viewportHeightPixels) ||
        viewportHeightPixels <= 0.0f || !std::isfinite(minHeight) || !std::isfinite(maxHeight) ||
        !(minHeight > 0.0f) || !(maxHeight > minHeight))
        return heights;
    heights.reserve(levelRelativeErrors.size());
    float previous = std::numeric_limits<float>::infinity();
    for (float error : levelRelativeErrors) {
        const double e = std::isfinite(error) ? std::max(double(error), 1e-6) : 1.0;
        double h = 2.0 * double(pixelError) / (e * double(viewportHeightPixels));
        h = std::clamp(h, double(minHeight), double(maxHeight));
        if (h >= double(previous)) h = double(previous) * 0.98;
        h = std::max(h, double(minHeight));
        float candidate = static_cast<float>(h);
        // A decreasing double can still round back to the preceding float.
        if (candidate >= previous) candidate = std::nextafter(previous, 0.0f);
        if (candidate < minHeight) break; // No room for another distinct level.
        heights.push_back(candidate);
        previous = candidate;
    }
    return heights;
}

// ── Pure scene view input and descriptor-based LOD selection ───────────────
struct MeshLodViewInput {
    math::vec3 eye{0.0f};
    math::mat4 view{1.0f};
    math::mat4 unjitteredProjection{1.0f};
    math::mat4 projection{1.0f};
    float nearPlane = 0.0f;
};

struct MeshLodGroupDesc {
    math::BoundingSphere bounds{};
    std::span<const float> coarsenScreenHeights{};
    std::span<const float> coarsenDistances{};
    float hysteresisFraction = 0.0f;
};

[[nodiscard]] inline std::uint32_t selectMeshLod(
    const MeshLodGroupDesc& group,
    const math::mat4& worldTransform,
    const FrameViews& views,
    float lodBias = 0.0f,
    std::optional<std::size_t> acceptedLevel = std::nullopt) noexcept {
    if (views.count == 0 || views.count > views.views.size()) return 0;
    const math::BoundingSphere worldBounds = math::transformBoundingSphere(group.bounds, worldTransform);
    const float bias = (std::isfinite(lodBias) && lodBias > 0.0f) ? lodBias : 1.0f;
    if (!group.coarsenScreenHeights.empty()) {
        const MeshLodScreenPolicy policy{
            .coarsenScreenHeights = group.coarsenScreenHeights,
            .hysteresisFraction = group.hysteresisFraction,
            .lodBias = bias,
        };
        return static_cast<std::uint32_t>(
            selectMeshLodByScreenHeight(policy, worldBounds, views, acceptedLevel));
    }
    if (!group.coarsenDistances.empty()) {
        const MeshLodPolicy policy{
            .coarsenDistances = group.coarsenDistances,
            .hysteresisFraction = group.hysteresisFraction,
        };
        return static_cast<std::uint32_t>(
            selectMeshLod(policy, worldBounds, views, acceptedLevel));
    }
    return 0;
}

[[nodiscard]] inline std::uint32_t selectMeshLod(
    const MeshLodGroupDesc& group,
    const math::mat4& worldTransform,
    std::span<const MeshLodViewInput> views,
    float lodBias = 0.0f,
    std::optional<std::size_t> acceptedLevel = std::nullopt) noexcept {
    if (views.empty() || views.size() > kMaxPresentationViews) return 0;
    FrameViews family{};
    family.count = static_cast<std::uint32_t>(views.size());
    for (std::size_t i = 0; i < views.size(); ++i) {
        family.views[i].eye = views[i].eye;
        family.views[i].view = views[i].view;
        family.views[i].unjitteredProjection = views[i].unjitteredProjection;
        family.views[i].projection = views[i].projection;
        family.views[i].nearPlane = views[i].nearPlane;
    }
    return selectMeshLod(group, worldTransform, family, lodBias, acceptedLevel);
}

} // namespace mgfx::scene
