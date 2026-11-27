#pragma once

// Copied terminal receipt for presentation-island teardown.
//
// Retirement happens *after* active session termination has already been
// resolved. A teardown failure is therefore an operational/process failure,
// not permission to rewrite why the durable session ended. Keeping the native
// result beside a bounded status preserves useful GPU/XR diagnostics without
// making Vulkan an authority over tracking, gameplay, or progression.

#include <cstdint>

namespace mdojo {

enum class PresentationRetirementStatus : std::uint8_t {
    NotRequired,
    Completed,
    Failed,
};

struct PresentationRetirementReceipt {
    PresentationRetirementStatus status = PresentationRetirementStatus::NotRequired;
    std::int32_t nativeResult = 0;

    [[nodiscard]] bool failed() const noexcept {
        return status == PresentationRetirementStatus::Failed;
    }
};

inline const char* presentationRetirementStatusName(
    PresentationRetirementStatus status) noexcept {
    switch (status) {
        case PresentationRetirementStatus::NotRequired: return "not-required";
        case PresentationRetirementStatus::Completed: return "completed";
        case PresentationRetirementStatus::Failed: return "failed";
    }
    return "not-required";
}

inline PresentationRetirementReceipt makePresentationRetirementReceipt(
    std::int32_t nativeResult) noexcept {
    return {
        .status = nativeResult == 0
            ? PresentationRetirementStatus::Completed
            : PresentationRetirementStatus::Failed,
        .nativeResult = nativeResult,
    };
}

}  // namespace mdojo
