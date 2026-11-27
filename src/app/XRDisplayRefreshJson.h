#pragma once

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>
#include "app/QuestEyeResolutionPolicy.h"
#include "mgfx/vk/XRDisplayRefresh.h"

namespace mdojo {
[[nodiscard]] inline float resolveQuestEffectiveRequestedRefreshHz(
    float explicitDisplayRefreshHz, std::string_view selectedRoomPath) noexcept {
    return explicitDisplayRefreshHz != 0.0f
        ? explicitDisplayRefreshHz
        : questRequestedDisplayRefreshHz(selectedRoomPath);
}
[[nodiscard]] inline const char* xrDisplayRefreshStatusName(mgfx::vk::XRDisplayRefreshRequestStatus status) {
    using S = mgfx::vk::XRDisplayRefreshRequestStatus;
    switch (status) {
        case S::Disabled: return "disabled";
        case S::Pending: return "pending";
        case S::Unsupported: return "unsupported";
        case S::EnumerationFailed: return "enumeration-failed";
        case S::RequestFailed: return "request-failed";
        case S::Accepted: return "accepted";
    }
    throw std::invalid_argument("unknown XR display refresh status");
}
[[nodiscard]] inline nlohmann::json xrDisplayRefreshJson(const mgfx::vk::XRDisplayRefreshFacts& facts) {
    using Json = nlohmann::json;
    if (!mgfx::vk::validXRDisplayRefreshRequest(facts.requestedHz) ||
        (facts.effectiveHz && !mgfx::vk::validXRObservedRefreshRate(*facts.effectiveHz)))
        throw std::invalid_argument("invalid XR display refresh facts");
    return {{"schema", "mdojoxr.xrDisplayRefresh.v1"},
        {"requestedHz", facts.requestedHz},
        {"effectiveHz", facts.effectiveHz ? Json(*facts.effectiveHz) : Json(nullptr)},
        {"extensionEnabled", facts.extensionEnabled}, {"requestAccepted", facts.requestAccepted},
        {"status", xrDisplayRefreshStatusName(facts.requestStatus)},
        {"nativeResult", facts.nativeResult ? Json(*facts.nativeResult) : Json(nullptr)},
        {"observationResult", facts.observationResult ? Json(*facts.observationResult) : Json(nullptr)}};
}
[[nodiscard]] inline bool xrDisplayRefreshQualified(
    const mgfx::vk::XRDisplayRefreshFacts& facts, float expectedHz) noexcept {
    return mgfx::vk::validXRDisplayRefreshRequest(expectedHz) &&
        facts.requestedHz == expectedHz && facts.extensionEnabled && facts.requestAccepted &&
        facts.nativeResult && *facts.nativeResult == 0 &&
        facts.requestStatus == mgfx::vk::XRDisplayRefreshRequestStatus::Accepted &&
        facts.effectiveHz && *facts.effectiveHz == expectedHz;
}
[[nodiscard]] inline bool xrDisplayRefresh90Qualified(const mgfx::vk::XRDisplayRefreshFacts& facts) noexcept {
    return xrDisplayRefreshQualified(facts, 90.0f);
}
} // namespace mdojo
