#pragma once
//
// mgfx/pbr/CullUniformPacker.h — Pure, NaN-safe GPU Frustum & HZB Culling Packer
//
// ============================================================================
// [EDUCATIONAL: Host-Side Gribb-Hartmann Plane Extraction & World Bounds Packing]
// ----------------------------------------------------------------------------
// Architectural Role:
//   `CullingPass` (`shaders/culling.comp`) performs two-phase (Early/Late)
//   frustum + Hierarchical Z-Buffer (HZB) occlusion culling over indirect draw
//   commands. It relies on two critical CPU -> GPU data contracts:
//     1. `worldBounds[]` (`BoundingSphere` SSBO, binding 0): each mesh's local
//        bounding sphere transformed into world space by `groupModel`.
//     2. `CullingPushConstants` (248 bytes): `view`, `proj`, six pre-normalized
//        Gribb-Hartmann frustum clip planes (`clipPlanes[6]`), draw/history
//        offsets, and HZB mip-0 dimensions.
//
//   Extracting this pure, Vulkan-device-free header in `mgfx::pbr` ensures:
//     - The column-major vs. algebraic-row hazard (`glm::row(proj * view, i)`)
//       and Vulkan `[0, 1]` near-plane convention (`row(2)`) live in one
//       unit-tested function (`extractFrustumClipPlanes`).
//     - Degenerate or non-finite view/projection inputs use permissive finite
//       fallback planes. Unavailable affine world bounds use CPU fail-open;
//       DrawQueue/FrameDrawIndex exclude them from generic indirect culling.
//     - Host-side frustum-sphere intersection (`testSphereAgainstFrustumPlanes`)
//       mirrors `culling.comp`'s `frustumCull()` for deterministic unit testing
//       without a `VkDevice`.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include <glm/gtc/matrix_access.hpp>

#include "mgfx/math/AffineSphereTransform.h"
#include "mgfx/pbr/ViewUniformPacker.h"

namespace mgfx::pbr {

inline constexpr std::uint32_t kCullingWorkgroupSize = 64u;
inline constexpr std::uint32_t kNumFrustumClipPlanes = 6u;

// Exact `shaders/culling.comp` push-constant layout (248 bytes).
struct CullingPushConstants {
    math::mat4 view{1.0f};
    math::mat4 proj{1.0f};
    // Six Gribb-Hartmann frustum planes in world space:
    //   [0]=left, [1]=right, [2]=bottom, [3]=top, [4]=near (Vulkan z>=0), [5]=far
    // Layout: vec4(nx, ny, nz, d); inside when dot(n, p) + d > -radius.
    math::vec4 clipPlanes[kNumFrustumClipPlanes]{};
    std::uint32_t drawCount = 0u;
    std::uint32_t outOffset = 0u;
    std::uint32_t cullMode = 0u;
    std::uint32_t historyBase = 0u;
    float hzbWidth = 1.0f;
    float hzbHeight = 1.0f;
};

static_assert(sizeof(CullingPushConstants) == 248,
              "CullingPushConstants must match culling.comp push-constant layout (248 bytes)");
static_assert(sizeof(CullingPushConstants) <= 256,
              "CullingPushConstants exceeds the 256-byte desktop push-constant budget");

struct CullingPushConstantInput {
    math::mat4 view{1.0f};
    math::mat4 proj{1.0f};
    std::uint32_t drawCount = 0u;
    std::uint32_t outOffset = 0u;
    std::uint32_t cullMode = 0u;
    std::uint32_t historyBase = 0u;
    float hzbWidth = 1.0f;
    float hzbHeight = 1.0f;
    // Optional pre-extracted Gribb-Hartmann frustum clip planes (`kNumFrustumClipPlanes`
    // entries) for `proj * view`. When non-null, `packCullingPushConstants()` copies
    // the pre-normalized planes directly, avoiding redundant `proj * view` 4x4
    // matrix multiplication and 6 `std::sqrt` normalizations across EarlyCull and LateCull.
    const math::vec4* precomputedClipPlanes = nullptr;
};

[[nodiscard]] inline bool isVec4Finite(const math::vec4& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) &&
           std::isfinite(v.z) && std::isfinite(v.w);
}

// Gribb-Hartmann extraction from the ROWS of a combined viewProj (proj * view)
// matrix. GLM is column-major, so glm::row() (not operator[], which yields
// columns) gives the true algebraic rows. Near plane is row(2) alone because
// GLM_FORCE_DEPTH_ZERO_TO_ONE puts clip.z in [0, 1] (Vulkan).
inline void extractFrustumClipPlanes(
    const math::mat4& viewProj,
    math::vec4 outPlanes[kNumFrustumClipPlanes]) noexcept {
    const math::mat4 vp = safeMat4Or(viewProj);

    const math::vec4 r0 = glm::row(vp, 0);
    const math::vec4 r1 = glm::row(vp, 1);
    const math::vec4 r2 = glm::row(vp, 2);
    const math::vec4 r3 = glm::row(vp, 3);

    const math::vec4 raw[kNumFrustumClipPlanes] = {
        r3 + r0,  // left   : clip.x >= -clip.w
        r3 - r0,  // right  : clip.x <=  clip.w
        r3 + r1,  // bottom : clip.y >= -clip.w
        r3 - r1,  // top    : clip.y <=  clip.w
        r2,       // near   : clip.z >= 0 (Vulkan zero-to-one)
        r3 - r2,  // far    : clip.z <=  clip.w
    };

    for (std::uint32_t i = 0; i < kNumFrustumClipPlanes; ++i) {
        if (!isVec4Finite(raw[i])) {
            // Fail closed to a permissive plane (dot(0, p) + 1 > -radius) so a
            // malformed matrix never injects NaN into GPU plane tests.
            outPlanes[i] = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            continue;
        }
        const math::vec3 n(raw[i].x, raw[i].y, raw[i].z);
        const float lenSq = glm::dot(n, n);
        if (std::isfinite(lenSq) && lenSq > math::kEpsilonNormalize) {
            const math::vec4 normalized = raw[i] / std::sqrt(lenSq);
            // A finite plane offset can overflow even when its normal can be
            // normalized. An unrepresentable plane must not reject geometry.
            outPlanes[i] = isVec4Finite(normalized)
                ? normalized : math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        } else if (!std::isfinite(lenSq)) {
            // Finite large normals can overflow a float dot product. Compute
            // only this exceptional length in double: preserving an unscaled
            // plane would compare a scaled distance against an unscaled radius.
            const double x = static_cast<double>(n.x);
            const double y = static_cast<double>(n.y);
            const double z = static_cast<double>(n.z);
            const double length = std::sqrt(x * x + y * y + z * z);
            outPlanes[i] = math::vec4(
                static_cast<float>(static_cast<double>(raw[i].x) / length),
                static_cast<float>(static_cast<double>(raw[i].y) / length),
                static_cast<float>(static_cast<double>(raw[i].z) / length),
                static_cast<float>(static_cast<double>(raw[i].w) / length));
        } else {
            // Degenerate (zero-normal) plane — e.g. an infinite far plane — is
            // preserved unnormalized so its w keeps the same sign.
            outPlanes[i] = raw[i];
        }
    }
}

inline void extractFrustumClipPlanes(
    const math::mat4& proj,
    const math::mat4& view,
    math::vec4 outPlanes[kNumFrustumClipPlanes]) noexcept {
    const math::mat4 safeProj = safeMat4Or(proj);
    const math::mat4 safeView = safeMat4Or(view);
    extractFrustumClipPlanes(safeProj * safeView, outPlanes);
}

enum class FrustumCullResult : std::uint8_t {
    Outside = 0,
    Intersecting = 1,
    Inside = 2,
};

struct BucketBoundsSummary {
    math::BoundingSphere worldBounds{math::vec3(0.0f), 0.0f};
    // False also when individually eligible spheres cannot produce a complete
    // trustworthy aggregate. Consumers must retain per-item fallback in that case.
    bool allItemsCullable = true;
    bool hasCullableItems = false;
};

struct BucketBoundsBuilder {
    math::vec3 aabbMin{std::numeric_limits<float>::max()};
    math::vec3 aabbMax{std::numeric_limits<float>::lowest()};
    bool allItemsCullable = true;
    bool hasCullableItems = false;

    void add(const math::BoundingSphere& worldBounds,
             bool cullingEligible,
             bool isIndirect,
             bool hasSkinning) noexcept {
        if (!cullingEligible || isIndirect || hasSkinning ||
            !std::isfinite(worldBounds.radius) || worldBounds.radius <= 0.0f ||
            !std::isfinite(worldBounds.center.x) ||
            !std::isfinite(worldBounds.center.y) ||
            !std::isfinite(worldBounds.center.z)) {
            allItemsCullable = false;
            return;
        }
        const math::vec3 r(worldBounds.radius);
        const math::vec3 lo = worldBounds.center - r;
        const math::vec3 hi = worldBounds.center + r;
        if (!std::isfinite(lo.x) || !std::isfinite(lo.y) || !std::isfinite(lo.z) ||
            !std::isfinite(hi.x) || !std::isfinite(hi.y) || !std::isfinite(hi.z)) {
            // A finite source sphere can overflow when expanded into an AABB.
            // Losing one contribution invalidates whole-bucket fast paths;
            // callers still retain the original individual draw bounds.
            allItemsCullable = false;
            return;
        }
        aabbMin = glm::min(aabbMin, lo);
        aabbMax = glm::max(aabbMax, hi);
        hasCullableItems = true;
    }

    [[nodiscard]] BucketBoundsSummary finalize() const noexcept {
        BucketBoundsSummary out{};
        out.allItemsCullable = allItemsCullable;
        out.hasCullableItems = hasCullableItems;
        if (hasCullableItems) {
            math::BoundingSphere candidate{};
            double radiusSquared = 0.0;
            for (int axis = 0; axis < 3; ++axis) {
                const float lo = aabbMin[axis];
                const float hi = aabbMax[axis];
                // Halve before adding: finite same-sign endpoints can have an
                // unrepresentable sum even though their midpoint is finite.
                const float center = 0.5f * lo + 0.5f * hi;
                if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi ||
                    !std::isfinite(center)) {
                    out.allItemsCullable = false;
                    return out;
                }
                candidate.center[axis] = center;
                const double extent = std::max(
                    std::abs(static_cast<double>(lo) - center),
                    std::abs(static_cast<double>(hi) - center));
                // center +/- radius was rounded to float during accumulation.
                // Bound that endpoint error once per axis here, rather than
                // issuing six outward-nextafter operations for every item.
                const double endpointMargin =
                    std::max(std::abs(static_cast<double>(lo)),
                             std::abs(static_cast<double>(hi))) *
                        std::numeric_limits<float>::epsilon() +
                    std::numeric_limits<float>::denorm_min();
                const double paddedExtent = extent + endpointMargin;
                radiusSquared += paddedExtent * paddedExtent;
            }
            const double radius = std::sqrt(radiusSquared) *
                (1.0 + 8.0 * std::numeric_limits<double>::epsilon());
            if (!std::isfinite(radius) ||
                radius > std::numeric_limits<float>::max()) {
                out.allItemsCullable = false;
                return out;
            }
            candidate.radius = std::nextafter(
                static_cast<float>(radius), std::numeric_limits<float>::infinity());
            if (!std::isfinite(candidate.radius) || candidate.radius <= 0.0f) {
                out.allItemsCullable = false;
                return out;
            }
            // Publish a complete conservative sphere, never independently
            // sanitized center/radius values that can describe another place.
            out.worldBounds = candidate;
        }
        return out;
    }
};

// 3-state sphere-frustum classification:
//   - Outside:      sphere lies completely outside at least one frustum plane (dist < -radius)
//   - Inside:       sphere lies completely inside all 6 frustum planes (dist >= +radius)
//   - Intersecting: sphere touches or straddles one or more frustum planes (-radius <= dist < +radius)
[[nodiscard]] inline FrustumCullResult classifySphereFrustum(
    const math::BoundingSphere& sphere,
    const math::vec4 clipPlanes[kNumFrustumClipPlanes]) noexcept {
    // Unknown bounds cannot establish that a draw is outside. Substituting
    // the origin or a point sphere would invent a position and could hide it.
    if (!std::isfinite(sphere.center.x) || !std::isfinite(sphere.center.y) ||
        !std::isfinite(sphere.center.z) || !std::isfinite(sphere.radius) ||
        sphere.radius < 0.0f) return FrustumCullResult::Intersecting;
    const math::vec3 center = sphere.center;
    const float radius = sphere.radius;
    bool fullyInside = true;
    for (std::uint32_t i = 0; i < kNumFrustumClipPlanes; ++i) {
        const math::vec3 n(clipPlanes[i].x, clipPlanes[i].y, clipPlanes[i].z);
        const float dist = glm::dot(n, center) + clipPlanes[i].w;
        if (!std::isfinite(dist)) {
            // Finite inputs can overflow before later terms cancel. An unknown
            // distance cannot reject or fast-accept a whole bucket.
            fullyInside = false;
            continue;
        }
        if (dist < -radius) {
            return FrustumCullResult::Outside;
        }
        if (dist < radius) {
            fullyInside = false;
        }
    }
    return fullyInside ? FrustumCullResult::Inside : FrustumCullResult::Intersecting;
}

// Evaluates whole-bucket frustum classification for fast-reject (Outside) and
// fast-accept (Inside). Fails safely to Intersecting (per-item test) when
// clipPlanes == nullptr, an item is uncullable, or the aggregate is unavailable.
[[nodiscard]] inline FrustumCullResult classifyBucketFrustum(
    const BucketBoundsSummary& summary,
    const math::vec4* clipPlanes) noexcept {
    if (!clipPlanes || !summary.allItemsCullable || !summary.hasCullableItems ||
        !std::isfinite(summary.worldBounds.center.x) ||
        !std::isfinite(summary.worldBounds.center.y) ||
        !std::isfinite(summary.worldBounds.center.z) ||
        !std::isfinite(summary.worldBounds.radius) ||
        summary.worldBounds.radius <= 0.0f) {
        return FrustumCullResult::Intersecting;
    }
    return classifySphereFrustum(summary.worldBounds, clipPlanes);
}

// Host-side mirror of `frustumCull(vec3 center, float radius)` in `culling.comp`.
[[nodiscard]] inline bool testSphereAgainstFrustumPlanes(
    const math::BoundingSphere& sphere,
    const math::vec4 clipPlanes[kNumFrustumClipPlanes]) noexcept {
    return classifySphereFrustum(sphere, clipPlanes) != FrustumCullResult::Outside;
}

// Convenience for isolated callers. Production classification retains one
// prepared affine transform across adjacent items. Failure returns the finite
// zero-radius sentinel used by CPU fail-open; GPU admission also needs validity.
[[nodiscard]] inline math::BoundingSphere transformBoundingSphereToWorld(
    const math::BoundingSphere& localBounds,
    const math::mat4& groupModel) noexcept {
    math::BoundingSphere worldBounds{math::vec3(0.0f), 0.0f};
    const math::AffineSphereTransform transform(groupModel);
    if (!transform.tryTransform(localBounds, worldBounds)) {
        return math::BoundingSphere{math::vec3(0.0f), 0.0f};
    }
    return worldBounds;
}

// Pre-transformed world-bounds frustum admission helper used by MeshPass and
// ShadowPass when `FrameDrawIndex::rebuild()` has already computed
// `item.worldBounds` once per frame. Fails open (returns true) when
// `clipPlanes == nullptr`, when the draw is not eligible for trustworthy CPU
// bounds culling (`!cullingEligible || isIndirect || hasSkinning`), or when
// world bounds have a non-positive/non-finite radius.
[[nodiscard]] inline bool isSphereWithinFrustum(
    const math::BoundingSphere& worldBounds,
    bool cullingEligible,
    bool isIndirect,
    bool hasSkinning,
    const math::vec4* clipPlanes) noexcept {
    if (!clipPlanes || !cullingEligible || isIndirect || hasSkinning) {
        return true;
    }
    if (!std::isfinite(worldBounds.radius) || worldBounds.radius <= 0.0f) {
        return true;
    }
    return testSphereAgainstFrustumPlanes(worldBounds, clipPlanes);
}

// Stereo-union bucket classification for VK_KHR_multiview single-pass stereo:
// Outside only when the bucket sphere lies completely outside BOTH eye frusta;
// Inside when completely inside EITHER eye frustum (all items are guaranteed
// visible in at least one eye, so per-item tests can be skipped).
[[nodiscard]] inline FrustumCullResult classifyBucketStereoFrustum(
    const BucketBoundsSummary& summary,
    const math::vec4* primaryClipPlanes,
    const math::vec4* secondaryClipPlanes) noexcept {
    const FrustumCullResult primary = classifyBucketFrustum(summary, primaryClipPlanes);
    if (!secondaryClipPlanes || primary == FrustumCullResult::Inside) {
        return primary;
    }
    const FrustumCullResult secondary = classifyBucketFrustum(summary, secondaryClipPlanes);
    if (secondary == FrustumCullResult::Inside) {
        return FrustumCullResult::Inside;
    }
    if (primary == FrustumCullResult::Outside && secondary == FrustumCullResult::Outside) {
        return FrustumCullResult::Outside;
    }
    return FrustumCullResult::Intersecting;
}

// Stereo-union per-item sphere frustum test for VK_KHR_multiview single-pass stereo.
[[nodiscard]] inline bool isSphereWithinStereoFrustum(
    const math::BoundingSphere& worldBounds,
    bool cullingEligible,
    bool isIndirect,
    bool hasSkinning,
    const math::vec4* primaryClipPlanes,
    const math::vec4* secondaryClipPlanes) noexcept {
    if (!primaryClipPlanes) {
        return true;
    }
    if (isSphereWithinFrustum(worldBounds, cullingEligible, isIndirect, hasSkinning,
                              primaryClipPlanes)) {
        return true;
    }
    if (!secondaryClipPlanes) {
        return false;
    }
    return isSphereWithinFrustum(worldBounds, cullingEligible, isIndirect, hasSkinning,
                                 secondaryClipPlanes);
}

// Evaluates only the view-space Z component of `viewMatrix * vec4(worldPos, 1.0f)`
// using 4 scalar multiplies + 3 adds instead of a full 4x4 matrix-vector product
// (16 multiplies + 12 adds). GLM is column-major, so `viewMatrix[col][2]` is the
// third algebraic row (view-space Z).
[[nodiscard]] inline float computeViewSpaceZ(
    const math::mat4& viewMatrix,
    const math::vec3& worldPos) noexcept {
    return viewMatrix[0][2] * worldPos.x +
           viewMatrix[1][2] * worldPos.y +
           viewMatrix[2][2] * worldPos.z +
           viewMatrix[3][2];
}

// Pre-transformed world-bounds overload used by MeshPass / ShadowPass when
// `FrameDrawIndex::rebuild()` has already computed `item.worldBounds` once per frame.
[[nodiscard]] inline bool isShadowCasterWithinFrustum(
    const math::BoundingSphere& worldBounds,
    bool cullingEligible,
    bool isIndirect,
    bool hasSkinning,
    const math::vec4* clipPlanes) noexcept {
    return isSphereWithinFrustum(
        worldBounds, cullingEligible, isIndirect, hasSkinning, clipPlanes);
}

// Host-side shadow-caster frustum admission helper used by MeshPass / ShadowPass.
// Fails open (returns true) when `clipPlanes == nullptr`, when the draw is not
// eligible for trustworthy CPU bounds culling (`!cullingEligible || isIndirect || hasSkinning`),
// or when local bounds are non-positive. Otherwise transforms `localBounds` by
// `groupModel` and tests against the 6 Gribb-Hartmann planes of the cascade or
// spot/directional shadow-atlas tile.
[[nodiscard]] inline bool isShadowCasterWithinFrustum(
    const math::BoundingSphere& localBounds,
    const math::mat4& groupModel,
    bool cullingEligible,
    bool isIndirect,
    bool hasSkinning,
    const math::vec4* clipPlanes) noexcept {
    if (!clipPlanes || !cullingEligible || isIndirect || hasSkinning) {
        return true;
    }
    if (!std::isfinite(localBounds.radius) || localBounds.radius <= 0.0f) {
        return true;
    }
    const math::BoundingSphere worldBounds =
        transformBoundingSphereToWorld(localBounds, groupModel);
    return isShadowCasterWithinFrustum(
        worldBounds, cullingEligible, isIndirect, hasSkinning, clipPlanes);
}

[[nodiscard]] inline constexpr std::uint32_t computeCullingWorkgroupCount(
    std::uint32_t drawCount,
    std::uint32_t workgroupSize = kCullingWorkgroupSize) noexcept {
    if (drawCount == 0u || workgroupSize == 0u) return 0u;
    return 1u + (drawCount - 1u) / workgroupSize;
}

[[nodiscard]] inline CullingPushConstants packCullingPushConstants(
    const CullingPushConstantInput& input) noexcept {
    CullingPushConstants pc{};
    pc.view = safeMat4Or(input.view);
    pc.proj = safeMat4Or(input.proj);
    if (input.precomputedClipPlanes != nullptr) {
        for (std::uint32_t i = 0; i < kNumFrustumClipPlanes; ++i) {
            pc.clipPlanes[i] = isVec4Finite(input.precomputedClipPlanes[i])
                ? input.precomputedClipPlanes[i]
                : math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        }
    } else {
        extractFrustumClipPlanes(pc.proj, pc.view, pc.clipPlanes);
    }
    pc.drawCount = input.drawCount;
    pc.outOffset = input.outOffset;
    pc.cullMode = input.cullMode;
    pc.historyBase = input.historyBase;
    pc.hzbWidth = std::max(1.0f, finiteOr(input.hzbWidth, 1.0f));
    pc.hzbHeight = std::max(1.0f, finiteOr(input.hzbHeight, 1.0f));
    return pc;
}

}  // namespace mgfx::pbr
