// Independent L02 room: rooml0201. Original room: room02s1.
#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "assets/DojoAssetIdentity.h"

namespace mdojo {

// Startup presentation intent, retained across recovery. Hardware-specific
// dimensions belong to the application; mGFX only receives an exact extent.
enum class QuestEyeResolution { RuntimeRecommended, Quest3Panel, RoomDefault };

[[nodiscard]] inline bool dojoRoomUsesQuest3PanelByDefault(
    std::string_view selectedRoomPath) noexcept {
    constexpr std::string_view kRoom02s1Canonical =
        "procedural://dojo-room?seed=42&decorationSeed=42&style=hangar&bays=6"
        "&perf=low&mode=lean&lights=off&dynamic=0&density=1";
    constexpr std::string_view kRoom02s2Canonical =
        "procedural://dojo-room?seed=42&decorationSeed=42&style=hangar&bays=6"
        "&perf=low&mode=lean&lights=off&dynamic=0&density=1&surfaces=baked-v3";
    return dojoRoomIsRoom01s(selectedRoomPath) ||
           selectedRoomPath == kRoom02s1Canonical ||
           selectedRoomPath == kRoom02s2Canonical ||
           selectedRoomPath == "room02s1" ||
           selectedRoomPath == "room02s2" ||
           selectedRoomPath.starts_with("procedural://rooml020") ||
           selectedRoomPath.starts_with("procedural://rooml010") ||
           selectedRoomPath.starts_with("procedural2a://") ||
           selectedRoomPath.starts_with("procedural2A://") ||
           selectedRoomPath.starts_with("procedural2b://") ||
           selectedRoomPath.starts_with("procedural2B://") ||
           selectedRoomPath.starts_with("rooml020") ||
           selectedRoomPath.starts_with("rooml010");
}

// Resolve only at the Quest composition boundary, after asset selection. The
// desktop viewport remains host-owned; explicit recommended mode is diagnostic.
[[nodiscard]] inline QuestEyeResolution resolveQuestEyeResolution(
    QuestEyeResolution requested, std::string_view selectedRoomPath) {
    switch (requested) {
        case QuestEyeResolution::RoomDefault:
            return dojoRoomUsesQuest3PanelByDefault(selectedRoomPath)
                ? QuestEyeResolution::Quest3Panel : QuestEyeResolution::RuntimeRecommended;
        case QuestEyeResolution::RuntimeRecommended:
        case QuestEyeResolution::Quest3Panel:
            return requested;
    }
    throw std::invalid_argument("Unknown Quest eye resolution policy");
}

// Request only; runtime observations and cadence remain separate evidence.
[[nodiscard]] inline float questRequestedDisplayRefreshHz(std::string_view /*selectedRoomPath*/) noexcept {
    return 0.0f;
}

struct QuestEyeExtent {
    std::uint32_t width, height;
};

[[nodiscard]] inline std::optional<QuestEyeExtent> resolveQuestFixedEyeExtent(
    QuestEyeResolution resolution, float eyeScale, float sceneScale) {
    if (!std::isfinite(eyeScale) || eyeScale < 0.5f || eyeScale > 1.0f)
        throw std::invalid_argument("Quest eye scale must be finite in [0.5, 1.0]");
    if (!std::isfinite(sceneScale) || sceneScale < 0.5f || sceneScale > 1.0f)
        throw std::invalid_argument("Quest scene scale must be finite in [0.5, 1.0]");
    switch (resolution) {
        case QuestEyeResolution::RuntimeRecommended:
        case QuestEyeResolution::RoomDefault:
            return std::nullopt;
        case QuestEyeResolution::Quest3Panel: {
            const float combined = eyeScale * sceneScale;
            return QuestEyeExtent{
                static_cast<std::uint32_t>(std::lround(2064.0 * combined)),
                static_cast<std::uint32_t>(std::lround(2208.0 * combined)),
            };
        }
    }
    throw std::invalid_argument("Unknown Quest eye resolution policy");
}

}  // namespace mdojo
