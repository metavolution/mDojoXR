#pragma once

#include "vk/RenderGraph.h"
#include "mgfx/FrameGraphContributionBudget.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/pbr/CameraSnapshot.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace mgfx {

// Upper envelope of the existing declarers, including dormant source paths.
// This reserves CPU graph storage only; it does not admit or create GPU effects.
// Adding a producer/resource must update its contribution alongside this table.
[[nodiscard]] constexpr vk::RenderGraphCapacity rendererFrameGraphCapacity() noexcept {
    constexpr std::size_t views = PresentationResourceKey::kMaxViews;
    constexpr std::size_t cascades = pbr::kNumShadowCascades;

    // ScenePass: light, early cull/draw, procedural, HZB, VRS, SSCS, fog,
    // late cull/draw, opaque copy, translucent.
    constexpr std::size_t scenePassesPerView = 16; // includes completed-opaque optical interval
    constexpr std::size_t reflectionPassesPerView = 1; // optional planar raster
    constexpr std::size_t postProducersPerView = 2; // optional TAA and Bloom
    constexpr std::size_t presentationPassesPerView = 5; // histogram, compose, optional AA, text, exit
    constexpr std::size_t globalPasses = 3; // graphics imports, transfer acquire, ready IBL upload
    constexpr std::size_t iblResources = 3; // irradiance, radiance, staging
    constexpr std::size_t sceneProbePasses = 2; // copy and host-read dependency
    constexpr std::size_t mediaFieldResources = 2; // primary procedural/mist plus environment
    constexpr std::size_t waterReceiverResources = 4; // two exact vertex/index publications
    constexpr std::size_t sceneProbeResources = 1; // bounded cold staging
    constexpr std::size_t sharedExposurePasses = 3; // seed/reset, reduction, history publication
    constexpr std::size_t shadowResources = cascades + 1; // atlas
    constexpr std::size_t shadowPasses = 2 * shadowResources; // draw + shader-read exit

    // HDR/depth/opaque copy/normal/velocity, TAA/Bloom, cluster grid/indices,
    // native target, and XR fragment density map. IDs persist across mono <->
    // stereo changes: count all three naming families, plus the one aliased
    // desktop SBS target.
    constexpr std::size_t resourcesPerNamingFamily = 24; // composition, split observation, paired depth history
    constexpr std::size_t namingFamilies = views + 1; // mono plus view lanes
    constexpr std::size_t sharedExposureResources = 3; // histogram, slot output, temporal history

    // Longest shadow name includes the decimal cascade index and exit suffix.
    std::size_t indexBytes = 1;
    for (std::size_t index = cascades == 0 ? 0 : cascades - 1; index >= 10; index /= 10) {
        ++indexBytes;
    }
    const std::size_t nameBytes = std::max({
        std::string_view{"Pass_ShadowCascade_"}.size() + indexBytes +
            std::string_view{"_ToShaderRead"}.size(),
        std::string_view{"Right_ProceduralWorldPass"}.size(),
        std::string_view{"Right_ExpectedPreviousDepth"}.size(),
        std::string_view{"Shared_AutoExposureHistogram"}.size(),
    });

    return {
        .resources = namingFamilies * resourcesPerNamingFamily + 1 +
                     shadowResources + sharedExposureResources + iblResources + sceneProbeResources +
                     waterReceiverResources + mediaFieldResources,
        .passes = globalPasses + shadowPasses + sharedExposurePasses + sceneProbePasses +
                  views * (scenePassesPerView + reflectionPassesPerView + postProducersPerView +
                           presentationPassesPerView),
        // Composition reads color/exposure/Bloom/normal/depth; scene draws
        // write depth/HDR/normal/velocity/expected depth. TAA publishes the
        // resolved color plus both paired history exits.
        .readsPerPass = 10, // includes separate optical interval and four receiver inputs
        .writesPerPass = 5,
        .imageExitsPerPass = 3,
        .nameBytes = nameBytes,
        // Inspected scene/shadow closures contain pointers, spans and native
        // handles. Sixteen native words leave margin over their current shapes;
        // new captures must satisfy graph byte/alignment/trivial-copy admission.
        .callbackBytesPerPass = 16 * sizeof(void*),
    };
}

// Counts compose; per-declaration limits are maximums, not sums. Check before
// adding so an invalid host budget cannot wrap into a smaller reservation.
[[nodiscard]] constexpr vk::RenderGraphCapacity rendererFrameGraphCapacity(
    const FrameGraphContributionBudget& host) {
    auto capacity = rendererFrameGraphCapacity();
    if (host.extraResources > std::numeric_limits<std::size_t>::max() - capacity.resources ||
        host.extraPasses > std::numeric_limits<std::size_t>::max() - capacity.passes) {
        throw std::overflow_error("RenderGraph: host contribution capacity overflow");
    }
    capacity.resources += host.extraResources;
    capacity.passes += host.extraPasses;
    capacity.readsPerPass = std::max(capacity.readsPerPass, host.readsPerPass);
    capacity.writesPerPass = std::max(capacity.writesPerPass, host.writesPerPass);
    capacity.imageExitsPerPass = std::max(capacity.imageExitsPerPass, host.imageExitsPerPass);
    capacity.nameBytes = std::max(capacity.nameBytes, host.nameBytes);
    capacity.callbackBytesPerPass = std::max(capacity.callbackBytesPerPass, host.callbackBytesPerPass);
    return capacity;
}

} // namespace mgfx
