// mgfx/RenderTelemetry.h -- read-only evidence about submitted/completed renderer work.
#pragma once

#include "mgfx/PresentationResourceKey.h"
#include "mgfx/ShaderContentIdentity.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mgfx {

// Prepared display-core shader inputs, not a full post-stack snapshot. Target 0
// means absent. GPU auto-exposure values remain unobserved. A neutral multiplier
// is known only when no auto-exposure owner was constructed; disabling an existing
// owner retains its adapted GPU value. Native submission qualifies this value.
struct RenderPostDisplayObservation {
    std::uint64_t targetGeneration = 0;
    float manualExposure = 0.0f;
    std::int32_t toneMapCurveId = 0;
    float bloomStrength = 0.0f;
    float vignetteStrength = 0.0f;
    float vignetteInner = 0.0f;
    float vignetteOuter = 0.0f;
    float fxaaStrength = 0.0f;
    float fxaaEdgeThreshold = 0.0f;
    float fxaaEdgeThresholdMin = 0.0f;
    float fxaaSubpix = 0.0f;
    bool autoExposureEnabled = false;
    float autoExposureMinLogLum = 0.0f;
    float autoExposureMaxLogLum = 0.0f;
};

// Lossless compact snapshot of the post factory's dense uint32 specialization
// bank: IDs 0..67 are Boolean effects, ID 68 is software sRGB encoding, and
// ID 69 is the post stage (direct, compose, resolve).
// Known only after its native pipeline was constructed. These are inputs, not
// evidence that a gated effect actually contributed to the image.
struct RenderPostFragmentSpecializationObservation {
    static constexpr std::uint32_t kEffectCount = 68;
    std::uint64_t enabledEffects0To63 = 0;
    // Low four bits correspond to effect IDs 64 through 67, respectively.
    std::uint8_t enabledEffects64To67 = 0;
    bool softwareSrgbEncode = false;
    std::uint32_t postStage = 0;
    bool known = false;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return known && (enabledEffects64To67 & 0xF0U) == 0U && postStage <= 2U;
    }
};

// Selected final post pipeline recipe. Numeric nativeColorFormat is VkFormat,
// kept handle/header-free for downstream value consumers. Target 0 is absent.
// These switches describe the post draw, not surface colorspace or display
// delivery; neither switch implies linear colorimetry for an unknown format.
struct RenderOutputEncodingObservation {
    std::uint64_t targetGeneration = 0;
    std::int32_t nativeColorFormat = 0;
    bool shaderSrgbEncode = false;
    bool attachmentSrgbEncodeKnown = false;
    bool attachmentSrgbEncode = false;
    bool composedImageAa = false;
    // Optional actual module-input content, copied from the selected owners.
    // Composition is required only for composed-image AA; zero counts are absent.
    GraphicsShaderContentIdentity finalPostShaders{};
    GraphicsShaderContentIdentity compositionShaders{};
    RenderPostFragmentSpecializationObservation finalSpecialization{};
    RenderPostFragmentSpecializationObservation compositionSpecialization{};
};

// Frozen presentation values associated with an accepted graphics submission.
// This is independent of GPU timing and proves neither fence completion nor
// display delivery. The host qualifies serials by its logical-device generation.
struct RenderFrameSubmissionObservation {
    struct Extent { std::uint32_t width = 0, height = 0; };
    std::uint64_t submissionSerial = 0;
    std::uint64_t swapchainGeneration = 0;
    std::uint64_t targetGeneration = 0;
    bool desktop = false;
    bool usesRetainedGeneration = false;
    std::uint32_t viewCount = 0;
    Extent surfaceExtent{};
    std::array<Extent, PresentationResourceKey::kMaxViews> outputExtents{};
    std::array<Extent, PresentationResourceKey::kMaxViews> sceneExtents{};
    // Actual committed opaque raster attachment samples, rather than quality intent.
    std::array<std::uint32_t, PresentationResourceKey::kMaxViews> sceneSamples{};
    // The sorted transparent scope can use 1x while opaque raster stays4x.
    std::array<std::uint32_t, PresentationResourceKey::kMaxViews> translucentSamples{};
    RenderPostDisplayObservation displayCore{};
    std::array<RenderOutputEncodingObservation, PresentationResourceKey::kMaxViews> outputEncodings{};
};

struct RenderPassGpuTiming {
    std::string name;
    double milliseconds = 0.0;
    std::uint32_t imageBarrierCount = 0;
    std::uint32_t bufferBarrierCount = 0;
};

// Non-overlapping host spans from one recording attempt, joined to that attempt's
// completed GPU sample. They exclude pre-collection setup and FrameLoop pacing;
// their sum is not total frame time. A direct graph caller may supply no CPU data.
struct RenderFrameCpuTiming {
    bool sampled = false;
    // Application collection callback, including bridge upload preparation.
    double drawCollectionMilliseconds = 0.0;
    // Draw-item extraction, candidate planning and completed-plan publication.
    double renderPlanMilliseconds = 0.0;
    // Graph reset, declaration, compilation and command recording only.
    double graphRecordMilliseconds = 0.0;
};

// Observation only: this value never grants authority to change quality,
// resolution, cadence, or mathematical production. A future adaptive policy
// may consume these facts through the normal request/transaction boundary.
struct RenderFrameGpuTelemetry {
    bool sampled = false;
    bool truncated = false;
    // Graphics-queue submission that produced this completed sample. This is
    // acceptance evidence, not merely a command-buffer recording sequence.
    std::uint64_t submissionSerial = 0;
    std::uint64_t targetGeneration = 0;
    std::uint32_t viewCount = 0;
    std::array<std::uint64_t, 2> viewPixelCounts{};
    RenderFrameCpuTiming cpuTiming{};
    // GPU envelope from the first timed graph pass begin to the last timed
    // pass end. This is the preferred adaptive-policy signal because summing
    // individual intervals may double-count overlapped pipeline stages.
    double graphMilliseconds = 0.0;
    // Sum of individual pass intervals: useful for attribution, not a promise
    // that passes are fully serialized on the device.
    double totalPassMilliseconds = 0.0;
    std::vector<RenderPassGpuTiming> passes;
};

} // namespace mgfx
