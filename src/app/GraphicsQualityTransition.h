#pragma once

// Transaction receipt for a same-device graphics-quality replacement.
//
// The public Mobile/Desktop x Low/High selection is already resolved by
// GraphicsQualityPolicy. This header deliberately owns no Vulkan resources and
// performs no reconstruction itself. The shared DojoPresentationGenerationOwner
// transaction stages/replaces Engine + DojoScene on an existing Context /
// FrameLoop; platform runtimes retain only host-retirement/recovery policy.
//
// Core invariant: `effective` changes only after the complete candidate has
// been constructed and published. A rejected request leaves the previous
// generation authoritative while its native presentation owners remain valid.
// Surface/device loss instead propagates to the owning host; keeping the C++
// generation alive cannot repair its invalid native ownership domain.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vulkan/vulkan.h>

#include "app/GraphicsQualityPolicy.h"

namespace mdojo {

enum class GraphicsQualityTransitionStatus : std::uint8_t {
    Unchanged,
    Applied,
    Rejected,
};

enum class GraphicsQualityTransitionFailure : std::uint8_t {
    None,
    RuntimeRetired,
    PresentationUnavailable,
    CandidatePreparationFailed,
    NativeDeviceReconstructionRequired,
};

// Last transaction phase reached, not a recovery decision or a native result.
// None also represents receipts from callers that supply no phase attribution.
enum class GraphicsQualityTransitionPhase : std::uint8_t {
    None = 0,
    Admission = 1,
    Retirement = 2,
    CandidateConstruction = 3,
    CandidateVerification = 4,
    Publication = 5,
};

// Same-device Engine/Scene rollback cannot repair either native ownership loss.
// Share this classification between retirement and candidate exception handling
// so neither path can describe an unusable accepted generation as safely kept.
[[nodiscard]] constexpr bool graphicsQualityResultInvalidatesPresentation(
    VkResult result) noexcept {
    return result == VK_ERROR_SURFACE_LOST_KHR || result == VK_ERROR_DEVICE_LOST;
}

struct GraphicsQualityTransitionReceipt {
    GraphicsQualityTransitionStatus status =
        GraphicsQualityTransitionStatus::Unchanged;
    GraphicsQualityTransitionFailure failure =
        GraphicsQualityTransitionFailure::None;
    ResolvedGraphicsQuality requested{};
    ResolvedGraphicsQuality effective{};

    // Monotonic within one presentation runtime. Generation 1 is the
    // construction-time selection; successful replacements increment it.
    std::uint64_t qualityGeneration = 1;

    // Read-only diagnostic: tells callers whether the new renderer request
    // changes construction-owned pass/attachment resources. The transition
    // currently rebuilds Engine + DojoScene either way because scene density is
    // part of the same quality authority.
    bool rendererOwnershipChanged = false;

    // Native failure from retiring active work or constructing its replacement.
    // VK_SUCCESS also covers non-native admission/preparation rejection;
    // it does not imply that an active-work retirement wait occurred. Surface or
    // device loss propagates to the host, rather than becoming ordinary rejection.
    VkResult presentationResult = VK_SUCCESS;

    // Failure reporting must also work when candidate allocation failed. Own
    // the text without allocating or borrowing error.what() past its catch.
    // Never used as recovery policy; failure/presentationResult carry typed facts.
    std::array<char, 256> diagnostic{};
    bool diagnosticTruncated = false;

    // Fixed-size descriptive context. Rejection retains the phase that failed;
    // Publication is assigned only after the complete generation commits.
    // Appended so existing aggregate field ordering remains intact.
    GraphicsQualityTransitionPhase phase = GraphicsQualityTransitionPhase::None;

    // Present only when an actual typed world-content error reached this
    // transaction; generic and native failures must not fabricate a code.
    

    void setDiagnostic(const char* text) noexcept {
        std::size_t count = 0;
        while (text != nullptr && count + 1 < diagnostic.size() && text[count] != '\0') {
            diagnostic[count] = text[count];
            ++count;
        }
        // Read before clearing the tail: text may refer to this receipt's buffer.
        diagnosticTruncated = text != nullptr && text[count] != '\0';
        while (count < diagnostic.size()) diagnostic[count++] = '\0';
    }

    [[nodiscard]] bool effectiveChanged() const noexcept {
        return status == GraphicsQualityTransitionStatus::Applied;
    }
};

[[nodiscard]] constexpr bool sameGraphicsSelection(
    const ResolvedGraphicsQuality& a,
    const ResolvedGraphicsQuality& b) noexcept {
    // Public intent plus the two supported construction-budget overrides.
    // Derived scene/material values are resolved by GraphicsQualityPolicy.
    return a.profile == b.profile && a.detail == b.detail && a.glow == b.glow &&
           a.room01sRecipe == b.room01sRecipe &&
           a.content.maxDrawItemsPerFrame == b.content.maxDrawItemsPerFrame &&
           a.content.maxCullingDrawsPerFrame == b.content.maxCullingDrawsPerFrame;
}

[[nodiscard]] constexpr const char* graphicsQualityTransitionStatusName(
    GraphicsQualityTransitionStatus status) noexcept {
    switch (status) {
        case GraphicsQualityTransitionStatus::Unchanged: return "unchanged";
        case GraphicsQualityTransitionStatus::Applied: return "applied";
        case GraphicsQualityTransitionStatus::Rejected: return "rejected";
    }
    return "unknown";
}

[[nodiscard]] constexpr const char* graphicsQualityTransitionPhaseName(
    GraphicsQualityTransitionPhase phase) noexcept {
    switch (phase) {
        case GraphicsQualityTransitionPhase::None: return "none";
        case GraphicsQualityTransitionPhase::Admission: return "admission";
        case GraphicsQualityTransitionPhase::Retirement: return "retirement";
        case GraphicsQualityTransitionPhase::CandidateConstruction:
            return "candidate-construction";
        case GraphicsQualityTransitionPhase::CandidateVerification:
            return "candidate-verification";
        case GraphicsQualityTransitionPhase::Publication: return "publication";
    }
    return "unknown";
}

[[nodiscard]] constexpr const char* graphicsQualityTransitionFailureName(
    GraphicsQualityTransitionFailure failure) noexcept {
    switch (failure) {
        case GraphicsQualityTransitionFailure::None: return "none";
        case GraphicsQualityTransitionFailure::RuntimeRetired: return "runtime-retired";
        case GraphicsQualityTransitionFailure::PresentationUnavailable:
            return "presentation-unavailable";
        case GraphicsQualityTransitionFailure::CandidatePreparationFailed:
            return "candidate-preparation-failed";
        case GraphicsQualityTransitionFailure::NativeDeviceReconstructionRequired:
            return "native-device-reconstruction-required";
    }
    return "unknown";
}

}  // namespace mdojo
