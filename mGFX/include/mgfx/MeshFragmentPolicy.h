#pragma once

#include <mgfx/MeshLightingContract.h>

#include <cstdint>

namespace mgfx {

// The stage passed to mesh.frag is also the source of consumer capability.
// Stages 0/1/2 return before the opaqueSceneMap sample. Keep this fact next
// to variant selection rather than inferring a consumer from resource ownership.
struct MeshFragmentPolicy {
    std::uint32_t lightingStage = 1U;

    // The bounded pair reads raw registry slots 0/1 without cluster indirection.
    // Stages 0/1/2 return before either light path. List known consumers rather
    // than treating the numeric stage as an increasing feature tier.
    [[nodiscard]] constexpr bool usesLightRegistry() const noexcept {
        return lightingStage == 3U || lightingStage == 4U;
    }

    [[nodiscard]] constexpr bool usesClusteredLighting() const noexcept {
        return lightingStage == 3U;
    }

    // Stages 1/2/4 return before cascade/atlas sampling. Raw directional
    // registry reads in stage 4 must not admit unobserved shadow-map work.
    [[nodiscard]] constexpr bool usesShadowMaps() const noexcept {
        return lightingStage == 3U;
    }

    [[nodiscard]] constexpr bool maySampleOpaqueScene() const noexcept {
        // Unknown/future stages remain conservative until explicitly qualified.
        return lightingStage == 3U;
    }
};

// Stage-3 small-rig direct loop. LightsBlock::activeCount is the exclusive
// occupied slot span (including None holes), not the host occupancy count.
// When it is in [1, kMeshDirectLightLoopMaxLights], mesh.frag iterates the registry
// slots [0, activeCount) directly instead of resolving a cluster list.  The
// light index is then dynamically uniform (no per-pixel log() depth slice, no
// ClusterGrid/ClusterIndices SSBO indirection), and the result is identical to
// the clustered walk: LightCull scans the very same [0, activeCount) prefix and
// evaluateLight() already returns zero outside every punctual range/cone.
// Both consumers include MeshLightingContract.h; no mirrored numeric limit.
inline constexpr std::uint32_t kMeshDirectLightLoopMaxLights =
    MGFX_MESH_DIRECT_LIGHT_LOOP_MAX_SLOTS;

// True only when a stage-3 mesh fragment actually dereferences the cluster
// lists for this frame's uploaded slot span. Zero lights take the legacy
// analytic fallback; small rigs take the direct loop.  Neither reads clusters,
// so LightCull may be omitted unless another consumer (scattering fog) exists.
[[nodiscard]] constexpr bool meshFragmentReadsClusterLists(
        std::uint32_t uploadedLightSlots) noexcept {
    return uploadedLightSlots > kMeshDirectLightLoopMaxLights;
}

[[nodiscard]] constexpr MeshFragmentPolicy resolveMeshFragmentPolicy(
        bool ambientProbe, bool directionalPair = false, bool clusteredStudioPbr = false) noexcept {
    return {clusteredStudioPbr ? 3U : directionalPair ? 4U : ambientProbe ? 2U : 1U};
}

} // namespace mgfx
