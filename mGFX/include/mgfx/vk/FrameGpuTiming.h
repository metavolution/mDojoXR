#pragma once

// GPU observations belong to the submission that produced them, not the host
// attempt that later retires its slot. No Vulkan calls or allocations here.
#include <cmath>
#include <array>
#include <cstddef>
#include <cstdint>

#include "mgfx/PresentationPathPolicy.h"
#include "mgfx/pbr/Tonemap.h"
#include "mgfx/vk/XRDiagnosticViewRecipe.h"

namespace mgfx::vk {

enum class GpuTimingStatus : std::uint8_t {
    Disabled, Unsupported, Ready, AllocationFailed, ReadFailed,
};

[[nodiscard]] constexpr const char* gpuTimingStatusName(GpuTimingStatus status) noexcept {
    switch (status) {
        case GpuTimingStatus::Disabled: return "disabled";
        case GpuTimingStatus::Unsupported: return "unsupported";
        case GpuTimingStatus::Ready: return "ready";
        case GpuTimingStatus::AllocationFailed: return "allocation-failed";
        case GpuTimingStatus::ReadFailed: return "read-failed";
    }
    return "unknown";
}

// A value copied after preparation and carried by the accepted slot. Formats
// are numeric API values, never borrowed image/pipeline handles. Content/shader
// provenance remains bound externally to the renderer generation and binary.
struct GpuTimingRenderRecipe {
    bool known = false;
    PresentationPathPlan presentation{};
    std::uint32_t sceneColorFormat = 0;
    std::uint32_t sceneDepthFormat = 0;
    std::uint32_t outputColorFormat = 0;
    bool bloomEnabled = false;
    bool autoExposureEnabled = false;
    bool operator==(const GpuTimingRenderRecipe&) const = default;

    [[nodiscard]] bool direct() const noexcept {
        return known && presentation.directForward();
    }
};

[[nodiscard]] inline const char* gpuStageLayoutName(const GpuTimingRenderRecipe& recipe) noexcept {
    if (!recipe.known) return "legacy-coarse-v1";
    return recipe.direct() ? "direct-scene-hud-resolve-v1" : "composite-view-post-v1";
}

// Fixed shader inputs, copied from recorded snapshots rather than current
// settings when a later host attempt retires the timestamps. This is deliberately
// not a census of every post effect or the adapted auto-exposure buffer.
enum class GpuImageDomain : std::uint8_t { Unknown, DirectFragment, QuestLeanComposite };

struct GpuImageFormation {
    bool known = false;
    float exposureScale = 0.0f;
    std::uint32_t tonemapCurve = 0;
    GpuImageDomain domain = GpuImageDomain::Unknown;
    float ditherCodeAmplitude = 0.0f;
    bool autoExposureEnabled = false;
    bool operator==(const GpuImageFormation&) const = default;

    [[nodiscard]] bool valid() const noexcept {
        // Share the shader-facing range with the public tone-map contract.
        return known && std::isfinite(exposureScale) && exposureScale >= 0.0f &&
            tonemapCurve < pbr::kTonemapCurveCount && std::isfinite(ditherCodeAmplitude) &&
            ditherCodeAmplitude >= 0.0f &&
            (domain == GpuImageDomain::DirectFragment ||
             (domain == GpuImageDomain::QuestLeanComposite && ditherCodeAmplitude == 0.0f));
    }
};

struct GpuDiagnosticProjection {
    std::array<float, 4> fov{};
    std::array<float, 16> matrix{}; // Exact column-major projection, before GPU packing.
    float nearM = 0.0f;
    float farM = 0.0f;
    bool operator==(const GpuDiagnosticProjection&) const = default;
};

// Only stable synthetic generation/projection inputs belong in window identity.
// Animated pose, navigation and time remain frame-local and deliberately absent.
struct GpuSyntheticViewRecipe {
    bool known = false;
    XRDiagnosticViewRecipe generator{};
    std::array<GpuDiagnosticProjection, 2> eyes{};
    bool operator==(const GpuSyntheticViewRecipe&) const = default;

    [[nodiscard]] bool valid() const noexcept {
        if (!known || !generator.valid()) return false;
        for (const auto& eye : eyes) {
            if (eye.fov != generator.fov || !std::isfinite(eye.nearM) ||
                !std::isfinite(eye.farM) || eye.nearM <= 0.0f || eye.farM <= eye.nearM)
                return false;
            for (const float coefficient : eye.matrix)
                if (!std::isfinite(coefficient)) return false;
            if (!(eye.matrix[0] > 0.0f && eye.matrix[5] < 0.0f) ||
                eye.matrix[11] != -1.0f || eye.matrix[15] != 0.0f) return false;
        }
        return true;
    }
};

struct GpuTimingWorkload {
    // Unique within one FrameLoop lifetime; host device identity distinguishes
    // reconstructed loops. Zero identifies a direct, non-Engine client.
    std::uint64_t renderer = 0;
    std::uint32_t qualityTier = UINT32_MAX; // opaque caller label, not policy
    std::uint32_t views = 1;
    // Committed scene raster target; zero means unavailable for direct clients.
    std::uint32_t sceneWidth = 0;
    std::uint32_t sceneHeight = 0;
    GpuTimingRenderRecipe renderRecipe{};
    GpuImageFormation imageFormation{};
    GpuSyntheticViewRecipe syntheticView{};
    bool operator==(const GpuTimingWorkload&) const = default;
};

struct GpuTimingIdentity {
    GpuTimingWorkload workload{};
    std::uint64_t submission = 0;
    std::uint64_t presentation = 0;
    std::uint32_t slot = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // Queue-accepted graphics serial for joining other completed observations.
    // `submission` remains the separate contiguous GPU-timing sequence; zero
    // means the native serial was not supplied by this timing producer.
    std::uint64_t nativeSubmissionSerial = 0;
};

// ---------------------------------------------------------------------------
// [EDUCATIONAL: Zero-Stall GPU Timestamp Attribution & Counter Wrap Safety]
//
// How do we attribute GPU frame time across logical render stages (Global +
// Shadows, Scene Opaque/Translucent + View Post, Auto-Exposure, and Final
// Swapchain Composition + HUD) without stalling the command queue or adding
// dummy RenderGraph passes?
//
//   1. Non-Blocking Fence-Retired Query Readback:
//      Timestamps are written into a per-frame-slot range of `m_gpuQueryPool`
//      during command recording (`vkCmdWriteTimestamp2`), but are ONLY read
//      back (`vkGetQueryPoolResults` without `VK_QUERY_RESULT_WAIT_BIT`) on a
//      subsequent CPU frame *after* `vkWaitForFences` has already proven the
//      submission's fence signaled.
//   2. Separation of Whole-Frame vs. Sub-Pass Queries (whole frame, four coarse boundaries, four optional endpoints):
//      Queries [0, 1] always bracket the whole `record(fc)` interval and are
//      read first in a dedicated 2-query readback. Queries [2..5] correspond
//      to the 4 `GpuStageMarker` positions at existing pass-index boundaries
//      inside `RenderGraph::execute`. Composite reads all four; an explicitly
//      attributed direct recipe reads only positions 0, 1, 3. The inactive
//      exposure position is never queried. Only complete required masks read
//      their stages, so
//      synthetic unit tests or custom `RecordFn` callbacks that omit stage
//      markers never cause `VK_NOT_READY` on the whole-frame interval.
//   3. Narrow-Bit Counter Wrap-Around Arithmetic:
//      Vulkan queues may expose timestamp counters narrower than 64 bits
//      (`timestampValidBits` in `[32, 64]`). Unsigned modular subtraction
//      `(end - begin) & mask` handles a single wrap-around across the valid
//      bit width before scaling by `timestampPeriod * 1e-9`.
// ---------------------------------------------------------------------------

enum class GpuStageMarker : std::uint8_t {
    ShadowsAndGlobalEnd = 0,
    SceneAndViewPostEnd = 1,
    ExposureEnd = 2,
    CompositionAndHudEnd = 3,
    Count = 4,
};

inline constexpr std::size_t kGpuStageMarkerCount =
    static_cast<std::size_t>(GpuStageMarker::Count);
inline constexpr std::uint32_t kAllGpuStageMarkersMask =
    (1u << kGpuStageMarkerCount) - 1u;
// Direct records global, scene/HUD/resolve, and final transport transitions.
// Index 2 (composite exposure) is inactive and must never be queried.
inline constexpr std::uint32_t kDirectGpuStageMarkersMask =
    kAllGpuStageMarkersMask & ~(1u << static_cast<std::uint32_t>(GpuStageMarker::ExposureEnd));
// Optional endpoints follow the four coarse boundaries; they are not stages.
inline constexpr std::uint32_t kGpuBloomViews = 2;
inline constexpr std::uint32_t kGpuBoundaryCount = kGpuStageMarkerCount + 2 * kGpuBloomViews;
inline constexpr std::uint32_t bloomBoundary(std::uint32_t view, bool end) noexcept {
    return static_cast<std::uint32_t>(kGpuStageMarkerCount) + 2 * view + (end ? 1u : 0u);
}
inline constexpr std::uint32_t kGpuQueriesPerSlot = 2u + kGpuBoundaryCount;

struct GpuBloomDurations {
    std::uint32_t recordedMask = 0;
    std::uint32_t availableMask = 0;
    std::array<double, kGpuBloomViews> seconds{};
    [[nodiscard]] bool complete(std::uint32_t views) const noexcept {
        return views > 0 && views <= kGpuBloomViews && availableMask == ((1u << views) - 1u);
    }
};

struct GpuStageDurations {
    // Stable storage slots; graph-specific report schemas supply the labels.
    // Direct uses sceneAndViewPostSeconds for scene/HUD/resolve and
    // compositionAndHudSeconds for release transitions; exposure is inactive.
    bool available = false;
    double shadowAndGlobalSeconds = 0.0;
    double sceneAndViewPostSeconds = 0.0;
    double exposureSeconds = 0.0;
    double compositionAndHudSeconds = 0.0;
};

// Explicit recorded view scopes, independent of timestamp availability. An
// uninstrumented recorder is unknown; a valid empty submission has zero views.
struct GpuRenderCoverage {
    bool known = false;
    std::uint32_t views = 0;
    [[nodiscard]] bool complete(std::uint32_t expected) const noexcept {
        return known && expected > 0 && views == expected;
    }
};

// CPU selections from one successfully recorded frame. These are observations,
// not stable workload identity, actual draw counts or GPU execution proof.
struct GpuFramePassSelection {
    bool known = false;
    bool shadowImagesOwned = false;
    bool hasShadowCasters = false;
    bool shadowRasterEnabled = false;
    bool translucentEnabled = false;
    bool hasGenericCullingDraws = false;

    [[nodiscard]] bool valid() const noexcept {
        return known && (!shadowRasterEnabled || shadowImagesOwned);
    }
};

// CPU-recorded guide draw commands per view; this is not GPU execution proof.
struct GpuGuideDrawRecording {
    bool known = false;
    std::uint32_t viewCount = 0;
    std::uint32_t recordedViewMask = 0;

    [[nodiscard]] bool valid() const noexcept {
        return known && viewCount >= 1 && viewCount <= 2 &&
               (recordedViewMask & ~((1u << viewCount) - 1u)) == 0;
    }
};

struct GpuTimingSample {
    GpuTimingIdentity identity{};
    bool retired = false;
    bool available = false;
    double seconds = 0.0; // meaningful only when available
    GpuStageDurations stages{};
    GpuBloomDurations bloom{};
    GpuRenderCoverage renderCoverage{};
    GpuFramePassSelection passSelection{};
    GpuGuideDrawRecording guideDrawRecording{};
};

struct GpuTimestampCapabilities {
    std::uint32_t validBits = 0;
    double periodNanoseconds = 0.0;

    [[nodiscard]] bool supported() const noexcept {
        return validBits != 0 && validBits <= 64 &&
               std::isfinite(periodNanoseconds) && periodNanoseconds > 0.0;
    }
};

class GpuTimingSlot {
public:
    [[nodiscard]] bool pending() const noexcept { return m_pending; }
    [[nodiscard]] bool allStageMarkersRecorded() const noexcept {
        const auto required = m_identity.workload.renderRecipe.direct()
            ? kDirectGpuStageMarkersMask : kAllGpuStageMarkersMask;
        return (m_stageMask & required) == required;
    }

    [[nodiscard]] std::uint32_t recordedMarkers() const noexcept { return m_stageMask; }

    // Call only after native queue acceptance and both whole-frame markers were
    // recorded. A rejected native submission leaves this slot empty.
    [[nodiscard]] bool accept(GpuTimingIdentity identity,
                              std::uint32_t stageMask = 0,
                              GpuRenderCoverage renderCoverage = {},
                              GpuFramePassSelection passSelection = {},
                              GpuGuideDrawRecording guideDrawRecording = {}) noexcept {
        if (m_pending || identity.submission == 0) return false;
        m_identity = identity;
        m_stageMask = stageMask;
        m_renderCoverage = renderCoverage;
        m_passSelection = passSelection.valid() ? passSelection : GpuFramePassSelection{};
        m_guideDrawRecording = guideDrawRecording.valid() ? guideDrawRecording : GpuGuideDrawRecording{};
        m_pending = true;
        return true;
    }

    [[nodiscard]] static bool ticksToSeconds(
        std::uint64_t begin, std::uint64_t end,
        GpuTimestampCapabilities capabilities, double& outSeconds) noexcept {
        if (!capabilities.supported()) return false;
        // Unsigned subtraction handles one wrap. Avoid shifting by 64, and
        // discard unused upper bits for queues with a narrower clock.
        const std::uint64_t mask = capabilities.validBits == 64
            ? UINT64_MAX : (std::uint64_t{1} << capabilities.validBits) - 1;
        const auto ticks = (end - begin) & mask;
        const double seconds = static_cast<double>(ticks) *
                               capabilities.periodNanoseconds * 1e-9;
        if (!std::isfinite(seconds) || seconds < 0.0) return false;
        outSeconds = seconds;
        return true;
    }

    // Caller must have retired the slot fence. Unavailable results consume the
    // observation too: stale query values must never be retried as a new frame.
    [[nodiscard]] GpuTimingSample retire(
        bool resultsAvailable, std::uint64_t begin, std::uint64_t end,
        GpuTimestampCapabilities capabilities) noexcept {
        if (!m_pending) return {};
        GpuTimingSample sample{.identity = m_identity, .retired = true,
                               .renderCoverage = m_renderCoverage,
                               .passSelection = m_passSelection,
                               .guideDrawRecording = m_guideDrawRecording};
        m_pending = false;
        m_stageMask = 0;
        m_renderCoverage = {};
        m_passSelection = {};
        m_guideDrawRecording = {};
        if (!resultsAvailable) return sample;
        double seconds = 0.0;
        if (!ticksToSeconds(begin, end, capabilities, seconds)) return sample;
        sample.available = true;
        sample.seconds = seconds;
        return sample;
    }

    static void populateBloom(GpuTimingSample& sample, std::uint32_t view,
                              std::uint64_t begin, std::uint64_t end,
                              GpuTimestampCapabilities capabilities) noexcept {
        if (!sample.available || view >= kGpuBloomViews ||
            (sample.identity.workload.renderRecipe.known &&
             !sample.identity.workload.renderRecipe.bloomEnabled)) return;
        double seconds = 0;
        if (!ticksToSeconds(begin, end, capabilities, seconds) || seconds > sample.seconds) return;
        sample.bloom.seconds[view] = seconds;
        sample.bloom.availableMask |= 1u << view;
    }

    static void populateStages(
        GpuTimingSample& sample, std::uint64_t frameBeginTicks,
        const std::uint64_t stageTicks[kGpuStageMarkerCount],
        GpuTimestampCapabilities capabilities) noexcept {
        if (!sample.available) return;
        std::array<double, kGpuStageMarkerCount> elapsed{};
        for (std::size_t i = 0; i < elapsed.size(); ++i) {
            if (i == 2 && sample.identity.workload.renderRecipe.direct()) {
                elapsed[i] = elapsed[i - 1]; // Inactive; not a measured interval.
                continue;
            }
            if (!ticksToSeconds(frameBeginTicks, stageTicks[i], capabilities, elapsed[i]) ||
                elapsed[i] > sample.seconds || (i > 0 && elapsed[i] < elapsed[i - 1])) return;
        }
        sample.stages.available = true;
        sample.stages.shadowAndGlobalSeconds = elapsed[0];
        sample.stages.sceneAndViewPostSeconds = elapsed[1] - elapsed[0];
        sample.stages.exposureSeconds = elapsed[2] - elapsed[1];
        sample.stages.compositionAndHudSeconds = elapsed[3] - elapsed[2];
    }

private:
    GpuTimingIdentity m_identity{};
    GpuRenderCoverage m_renderCoverage{};
    GpuFramePassSelection m_passSelection{};
    GpuGuideDrawRecording m_guideDrawRecording{};
    std::uint32_t m_stageMask = 0;
    bool m_pending = false;
};

} // namespace mgfx::vk
