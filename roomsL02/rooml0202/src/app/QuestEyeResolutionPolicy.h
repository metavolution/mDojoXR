// Independent L01 room: rooml0202. Original room: room03s2.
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
           selectedRoomPath.starts_with("procedural2a://") ||
           selectedRoomPath.starts_with("procedural2A://") ||
           selectedRoomPath.starts_with("procedural2b://") ||
           selectedRoomPath.starts_with("procedural2B://") ||
           selectedRoomPath.starts_with("rooml020");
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
[[nodiscard]] inline float questRequestedDisplayRefreshHz(std::string_view selectedRoomPath) noexcept {
    return selectedRoomPath=="rooml0202" ||
        selectedRoomPath=="procedural2a://rooml0202/zen-enclosed-v1" ? 90.0f : 0.0f;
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
            return std::nullopt;
        case QuestEyeResolution::Quest3Panel:
            if (eyeScale != 1.0f || sceneScale != 1.0f)
                throw std::invalid_argument("Quest panel resolution requires eye and scene scales of 1.0");
            return QuestEyeExtent{2064, 2208};
        case QuestEyeResolution::RoomDefault:
            throw std::invalid_argument("Quest room resolution must be resolved before allocation");
    }
    throw std::invalid_argument("Unknown Quest eye resolution policy");
}

} // namespace mdojo
