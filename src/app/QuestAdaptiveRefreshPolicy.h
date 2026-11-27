#pragma once

// Adaptive Quest 3 refresh-rate & foveation policy (`E4` / `--xr-refresh-hz=auto`).
//
// Opt-in only (`--xr-refresh-hz=auto` / `mdojoxr.xrRefreshHz=auto`). The default
// (`0`) and all explicit numeric overrides (`72`, `80`, `90`, `120`) preserve
// existing deterministic startup behavior unchanged.
//
// Tier classification:
//   - Heavy Proc2B Sanctuary / Forest worlds (`room03b`, `room04b1..3`, `room05b/c`,
//     `forest-lichtung*`, `proc2b-forest*`, `rooml010{5,6,7,9}`, `rooml020{5,6,8,9,11}`,
//     `rooml0212`):
//     90 Hz target + `Dynamic` XR_FB_foveation when foveation was not explicitly
//     overridden and live screenshot readback (`MGFX_XR_CAPTURE=1` / capture > 0)
//     is inactive.
//   - Fast (<7 ms) Room01s / Room02s* / Proc2A / Proc2B2 worlds (`room01s*`,
//     `room02s*`, `room03a`, `room03m`, `room03s2`, `room03x*`, `room04x1`,
//     `room04a1`, `room03b2`, `proc2b2-forest*`, `rooml010{1..4,8}`,
//     `rooml020{1..4,7}`, `rooml0210`):
//     120 Hz target (with clean fallback to 90 Hz when runtime supportedRates
//     omits 120 Hz) + `Low` (Direct2) / `Dynamic` (Direct4) XR_FB_foveation
//     when eligible and live capture is inactive.

#include <array>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string_view>

#include "app/GraphicsQualityPolicy.h"
#include "app/QuestEyeResolutionPolicy.h"
#include "app/QuestFoveationPolicy.h"
#include "assets/DojoAssetIdentity.h"
#include "mgfx/vk/XRDisplayRefresh.h"

namespace mdojo {

enum class QuestAdaptiveRefreshTier : std::uint8_t {
    HeavySanctuaryForest90Hz,
    FastCourt120Hz,
    Default90Hz,
};

[[nodiscard]] constexpr std::string_view questAdaptiveRefreshTierName(
    QuestAdaptiveRefreshTier tier) noexcept {
    switch (tier) {
        case QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz:
            return "heavy-sanctuary-forest-90hz";
        case QuestAdaptiveRefreshTier::FastCourt120Hz:
            return "fast-court-120hz";
        case QuestAdaptiveRefreshTier::Default90Hz:
            return "default-90hz";
    }
    return "unknown";
}

[[nodiscard]] inline bool questLiveCaptureActive(
    std::uint32_t captureAfterSeconds = 0) noexcept {
    if (captureAfterSeconds > 0) return true;
    const char* env = std::getenv("MGFX_XR_CAPTURE");
    return env != nullptr && std::string_view(env) == "1";
}

namespace detail {

[[nodiscard]] constexpr bool isFastProc2B2Host(std::string_view host) noexcept {
    return host == "room03b2" || host == "proc2b2-forest" ||
           host == "rooml0108" || host == "rooml0207" ||
           host == "rooml0210";
}

[[nodiscard]] constexpr bool isHeavyProc1Host(std::string_view host) noexcept {
    return host == "rooml0105" || host == "rooml0106" ||
           host == "rooml0107" || host == "rooml0109" ||
           host == "rooml0205" || host == "rooml0206" ||
           host == "rooml0208" || host == "rooml0209" ||
           host == "rooml0211" || host == "rooml0212";
}

[[nodiscard]] constexpr bool isFastProc1Host(std::string_view host) noexcept {
    return host == "rooml0101" || host == "rooml0102" ||
           host == "rooml0103" || host == "rooml0104" ||
           host == "rooml0108" || host == "rooml0201" ||
           host == "rooml0202" || host == "rooml0203" ||
           host == "rooml0204" || host == "rooml0207" ||
           host == "rooml0210";
}

[[nodiscard]] constexpr std::string_view extractUriHost(
    std::string_view uri, std::size_t schemePrefixLen) noexcept {
    const std::string_view rest = uri.substr(schemePrefixLen);
    const std::size_t end = rest.find_first_of("?/#");
    return end == std::string_view::npos ? rest : rest.substr(0, end);
}

}  // namespace detail

[[nodiscard]] inline QuestAdaptiveRefreshTier classifyQuestAdaptiveRefreshTier(
    std::string_view roomAssetPath) noexcept {
    if (roomAssetPath.starts_with("procedural2b://") ||
        roomAssetPath.starts_with("procedural2B://")) {
        const std::string_view host = detail::extractUriHost(roomAssetPath, 15);
        return detail::isFastProc2B2Host(host)
            ? QuestAdaptiveRefreshTier::FastCourt120Hz
            : QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz;
    }
    if (roomAssetPath.starts_with("procedural2a://") ||
        roomAssetPath.starts_with("procedural2A://")) {
        return QuestAdaptiveRefreshTier::FastCourt120Hz;
    }
    if (roomAssetPath.starts_with("procedural://")) {
        const std::string_view host = detail::extractUriHost(roomAssetPath, 13);
        if (host.starts_with("forest-lichtung")) {
            return QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz;
        }
        if (detail::isHeavyProc1Host(host)) {
            return QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz;
        }
        if (host == "dojo-room" || detail::isFastProc1Host(host)) {
            return QuestAdaptiveRefreshTier::FastCourt120Hz;
        }
    }

    if (dojoRoomIsRoom01s(roomAssetPath) ||
        roomAssetPath.starts_with("room01s") ||
        roomAssetPath.starts_with("room02s") ||
        detail::isFastProc2B2Host(roomAssetPath) ||
        roomAssetPath.starts_with("proc2b2-forest") ||
        detail::isFastProc1Host(roomAssetPath) ||
        roomAssetPath == "room03a" || roomAssetPath == "room03m" ||
        roomAssetPath == "room03s2" || roomAssetPath == "room03x" ||
        roomAssetPath == "room03x2" || roomAssetPath == "room04x1" ||
        roomAssetPath == "room04a1") {
        return QuestAdaptiveRefreshTier::FastCourt120Hz;
    }

    if (detail::isHeavyProc1Host(roomAssetPath) ||
        roomAssetPath == "room03b" || roomAssetPath == "room04b1" ||
        roomAssetPath == "room04b2" || roomAssetPath == "room04b3" ||
        roomAssetPath == "room05b" || roomAssetPath == "room05c" ||
        roomAssetPath == "forest-astra" ||
        roomAssetPath.starts_with("forest-lichtung") ||
        roomAssetPath.starts_with("proc2b-forest")) {
        return QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz;
    }

    return QuestAdaptiveRefreshTier::Default90Hz;
}

[[nodiscard]] inline float resolveQuestAdaptiveRefreshRate(
    float desiredHz, std::span<const float> supportedRates) noexcept {
    if (desiredHz == 0.0f || supportedRates.empty()) {
        return desiredHz;
    }
    if (mgfx::vk::containsXRDisplayRefreshRate(supportedRates, desiredHz)) {
        return desiredHz;
    }
    constexpr std::array<float, 3> k120Fallback{90.0f, 80.0f, 72.0f};
    constexpr std::array<float, 2> k90Fallback{80.0f, 72.0f};
    const std::span<const float> ladder = desiredHz == 120.0f
        ? std::span<const float>(k120Fallback)
        : std::span<const float>(k90Fallback);
    for (const float candidate : ladder) {
        if (mgfx::vk::containsXRDisplayRefreshRate(supportedRates, candidate)) {
            return candidate;
        }
    }
    return 0.0f;
}

struct QuestAdaptiveRefreshPlan {
    QuestAdaptiveRefreshTier tier = QuestAdaptiveRefreshTier::Default90Hz;
    float targetRefreshHz = 90.0f;
    float effectiveRefreshHz = 90.0f;
    bool refreshFallbackApplied = false;
    QuestFoveationMode foveationMode = QuestFoveationMode::Off;
    bool foveationEscalated = false;
};

[[nodiscard]] inline QuestAdaptiveRefreshPlan resolveQuestAdaptiveRefreshPlan(
    std::string_view roomAssetPath,
    const ResolvedGraphicsQuality& graphics,
    QuestFoveationMode explicitFoveation,
    bool foveationExplicitlySet,
    bool liveCaptureActive,
    QuestEyeResolution eyeResolution = QuestEyeResolution::RoomDefault,
    float eyeScale = 1.0f,
    float sceneScale = 1.0f,
    std::span<const float> supportedRefreshRates = {}) {
    QuestAdaptiveRefreshPlan plan{};
    plan.tier = classifyQuestAdaptiveRefreshTier(roomAssetPath);
    plan.targetRefreshHz =
        plan.tier == QuestAdaptiveRefreshTier::FastCourt120Hz ? 120.0f : 90.0f;
    plan.effectiveRefreshHz =
        resolveQuestAdaptiveRefreshRate(plan.targetRefreshHz, supportedRefreshRates);
    plan.refreshFallbackApplied = plan.effectiveRefreshHz != plan.targetRefreshHz;
    plan.foveationMode = explicitFoveation;

    if (foveationExplicitlySet ||
        explicitFoveation != QuestFoveationMode::Off ||
        liveCaptureActive) {
        return plan;
    }

    const QuestEyeResolution resolvedEye =
        resolveQuestEyeResolution(eyeResolution, roomAssetPath);
    const bool directMobileEligible =
        dojoRoomUsesQuest3PanelByDefault(roomAssetPath) &&
        graphics.profile == GraphicsProfile::Mobile &&
        graphics.detail != GraphicsDetail::Low &&
        (graphics.room01sRecipe == Room01sRenderRecipe::Direct2 ||
         graphics.room01sRecipe == Room01sRenderRecipe::Direct4) &&
        resolvedEye == QuestEyeResolution::Quest3Panel &&
        eyeScale == 1.0f &&
        sceneScale == 1.0f;

    if (!directMobileEligible) {
        return plan;
    }

    if (plan.tier == QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz) {
        plan.foveationMode = QuestFoveationMode::Dynamic;
        plan.foveationEscalated = true;
    } else if (plan.tier == QuestAdaptiveRefreshTier::FastCourt120Hz) {
        plan.foveationMode = graphics.room01sRecipe == Room01sRenderRecipe::Direct2
            ? QuestFoveationMode::Low
            : QuestFoveationMode::Dynamic;
        plan.foveationEscalated = true;
    }

    return plan;
}

}  // namespace mdojo
