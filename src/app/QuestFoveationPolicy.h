#pragma once

// Controlled Quest fixed-foveation experiment policy (`C05` / `U03.2`).
//
// `Off` (default) preserves the existing creation path (`FragmentDensityBackend::Existing`,
// no `XR_FB_foveation` profile).
// `None`, `Low`, `Medium`, `High`, and `Dynamic` opt into `FragmentDensityMap`
// with `deferredMapViews = true` (`vkImageViewFragmentDensityMapDeferred = VK_TRUE`)
// on Quest 3 (`Adreno 740`) `Room01s` (`Mobile Medium/High`, `direct2` / `direct4`,
// fixed panel `2064x2208`, unit scales). `Dynamic` selects `High` + dynamic scaling.

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "app/GraphicsQualityPolicy.h"
#include "app/QuestEyeResolutionPolicy.h"
#include "assets/DojoAssetIdentity.h"
#include "mgfx/vk/FragmentDensityMapPolicy.h"
#include "mgfx/vk/XRFixedFoveation.h"

namespace mdojo {

enum class QuestFoveationMode : std::uint8_t {
    Off,
    None,
    Low,
    Medium,
    High,
    Dynamic,
};

[[nodiscard]] constexpr std::string_view questFoveationModeName(
    QuestFoveationMode mode) noexcept {
    switch (mode) {
        case QuestFoveationMode::Off: return "off";
        case QuestFoveationMode::None: return "none";
        case QuestFoveationMode::Low: return "low";
        case QuestFoveationMode::Medium: return "medium";
        case QuestFoveationMode::High: return "high";
        case QuestFoveationMode::Dynamic: return "dynamic";
    }
    return "invalid";
}

[[nodiscard]] inline bool parseQuestFoveationMode(
    std::string_view text, QuestFoveationMode& out) noexcept {
    if (text == "off") out = QuestFoveationMode::Off;
    else if (text == "none") out = QuestFoveationMode::None;
    else if (text == "low") out = QuestFoveationMode::Low;
    else if (text == "medium") out = QuestFoveationMode::Medium;
    else if (text == "high") out = QuestFoveationMode::High;
    else if (text == "dynamic") out = QuestFoveationMode::Dynamic;
    else return false;
    return true;
}

struct QuestFoveationPlan {
    QuestFoveationMode mode = QuestFoveationMode::Off;
    mgfx::vk::FragmentDensityDeviceRequest fragmentDensityRequest{};
    std::optional<mgfx::vk::XRFixedFoveationRequest> fixedFoveation{};
};

[[nodiscard]] inline QuestFoveationPlan resolveQuestFoveationPlan(
    QuestFoveationMode mode,
    std::string_view roomAssetPath,
    const ResolvedGraphicsQuality& graphics,
    QuestEyeResolution eyeResolution,
    float eyeScale,
    float sceneScale) {
    QuestFoveationPlan plan;
    plan.mode = mode;
    if (mode == QuestFoveationMode::Off) {
        return plan;
    }
    if (mode != QuestFoveationMode::None && mode != QuestFoveationMode::Low &&
        mode != QuestFoveationMode::Medium && mode != QuestFoveationMode::High &&
        mode != QuestFoveationMode::Dynamic) {
        throw std::invalid_argument("invalid Quest foveation mode");
    }
    if (!dojoRoomUsesQuest3PanelByDefault(roomAssetPath) ||
        graphics.profile != GraphicsProfile::Mobile ||
        graphics.detail == GraphicsDetail::Low ||
        (graphics.room01sRecipe != Room01sRenderRecipe::Direct2 &&
         graphics.room01sRecipe != Room01sRenderRecipe::Direct4) ||
        eyeResolution != QuestEyeResolution::Quest3Panel ||
        eyeScale != 1.0f || sceneScale != 1.0f) {
        throw std::invalid_argument(
            "Quest fixed foveation (none|low|medium|high|dynamic) requires a native-panel room, "
            "Mobile Medium/High, explicit direct2/direct4, panel resolution, and unit eye/scene scales");
    }
    plan.fragmentDensityRequest = mgfx::vk::FragmentDensityDeviceRequest{
        .backend = mgfx::vk::FragmentDensityBackend::FragmentDensityMap,
        .deferredMapViews = true,
    };
    auto level = mgfx::vk::XRFixedFoveationLevel::None;
    bool dynamic = false;
    switch (mode) {
        case QuestFoveationMode::Off:
        case QuestFoveationMode::None:
            level = mgfx::vk::XRFixedFoveationLevel::None;
            break;
        case QuestFoveationMode::Low:
            level = mgfx::vk::XRFixedFoveationLevel::Low;
            break;
        case QuestFoveationMode::Medium:
            level = mgfx::vk::XRFixedFoveationLevel::Medium;
            break;
        case QuestFoveationMode::High:
            level = mgfx::vk::XRFixedFoveationLevel::High;
            break;
        case QuestFoveationMode::Dynamic:
            level = mgfx::vk::XRFixedFoveationLevel::High;
            dynamic = true;
            break;
    }
    plan.fixedFoveation = mgfx::vk::XRFixedFoveationRequest{
        .level = level,
        .mapFormat = VK_FORMAT_R8G8_UNORM,
        .dynamic = dynamic,
    };
    return plan;
}

}  // namespace mdojo
