// Independent L02 room: rooml0202. Original room: room03s2.
#pragma once

// SceneAssetSelection — Construction-time policy mapping user-facing asset options
// to the concrete URI or GLB path that `DojoScene` is allowed to adopt.
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Keeping URI/path resolution above both `--preflight-assets` and renderer startup
// guarantees that preflight validation and live GPU adoption can never drift apart.
// Procedural 2A (`room03a`, `room03m`, `room03x`, `room03x2`, `room03s2`, `room04x1`,
// `room04a1`) and Procedural 2B (`room03b`, `room03b2`, `room04b1..3`, `room05b..c`)
// rooms are dispatched through a single ordered route table (`kProceduralRoomRoutes`),
// where more specific prefixes (`room03b2` before `room03b`, `room03x2` before `room03x`)
// precede broader families, and family/CLI-exclusivity traits live alongside each route.
// ───────────────────────────────────────────────────────────────────────────

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "app/AppOptions.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room03aSelection.h"
#include "app/Room03b2Selection.h"
#include "app/Room03bSelection.h"
#include "app/Room03mSelection.h"
#include "app/Room03s2Selection.h"
#include "app/Room03x2Selection.h"
#include "app/Room03xSelection.h"
#include "app/Room04b1Selection.h"
#include "app/Room04b2Selection.h"
#include "app/Room04b3Selection.h"
#include "app/Room05cSelection.h"
#include "app/Room05bSelection.h"
#include "app/Room04x1Selection.h"
#include "app/Room04a1Selection.h"
#include "render/DojoForestRoom.h"
#include "render/procedural/ProceduralDojoRoom.h"

namespace mdojo {

inline void validateNoOpRoomSelection(const AppOptions&) noexcept {}

enum class ProceduralRoomFamily : std::uint8_t {
    Procedural2A,
    Procedural2B,
};

struct ProceduralRoomRoute {
    std::string_view workloadId;
    bool (*matches)(std::string_view) noexcept;
    std::string (*resolveUri)(std::string_view);
    void (*applySelection)(AppOptions&, std::string_view);
    void (*validateSelection)(const AppOptions&);
    ProceduralRoomFamily family = ProceduralRoomFamily::Procedural2A;
    bool exclusiveSingleRoomOption = false;
};

inline constexpr std::array<ProceduralRoomRoute, 14> kProceduralRoomRoutes{{
    {"room05b", isRoom05bUri, resolveRoom05bUri, applyRoom05bSelection, validateNoOpRoomSelection, ProceduralRoomFamily::Procedural2B, false},
    {"room05c", isRoom05cUri, resolveRoom05cUri, applyRoom05cSelection, validateNoOpRoomSelection, ProceduralRoomFamily::Procedural2B, false},
    {"room04b3", isProcedural2B4B3RoomUri, resolveRoom04B3Uri, applyRoom04B3Selection, validateNoOpRoomSelection, ProceduralRoomFamily::Procedural2B, false},
    {"room04b2", isProcedural2B4B2RoomUri, resolveRoom04B2Uri, applyRoom04B2Selection, validateNoOpRoomSelection, ProceduralRoomFamily::Procedural2B, false},
    {"room04b1", isProcedural2B4RoomUri, resolveRoom04B1Uri, applyRoom04B1Selection, validateNoOpRoomSelection, ProceduralRoomFamily::Procedural2B, false},
    {"room03b2", isProcedural2B2RoomUri, resolveRoom03B2Uri, applyRoom03B2Selection, validateNoOpRoomSelection, ProceduralRoomFamily::Procedural2B, false},
    {"room03b", isProcedural2BRoomUri, resolveRoom03BUri, applyRoom03BSelection, validateNoOpRoomSelection, ProceduralRoomFamily::Procedural2B, false},
    {"room03m", isRoom03m, resolveRoom03m, applyRoom03mSelection, validateRoom03mSelection, ProceduralRoomFamily::Procedural2A, false},
    {"room03x2", isRoom03x2, resolveRoom03x2, applyRoom03x2Selection, validateRoom03x2Selection, ProceduralRoomFamily::Procedural2A, true},
    {"room03x", isRoom03x, resolveRoom03x, applyRoom03xSelection, validateRoom03xSelection, ProceduralRoomFamily::Procedural2A, true},
    {"rooml0202", isRoom03s2, resolveRoom03s2, applyRoom03s2Selection, validateRoom03s2Selection, ProceduralRoomFamily::Procedural2A, true},
    {"room04x1", isRoom04x1, resolveRoom04x1, applyRoom04x1Selection, validateRoom04x1Selection, ProceduralRoomFamily::Procedural2A, true},
    {"room04a1", isRoom04a1, resolveRoom04a1, applyRoom04a1Selection, validateRoom04a1Selection, ProceduralRoomFamily::Procedural2A, true},
    {"room03a", isRoom03a, resolveRoom03a, applyRoom03aSelection, validateRoom03aSelection, ProceduralRoomFamily::Procedural2A, false},
}};

[[nodiscard]] inline const ProceduralRoomRoute* findProceduralRoomRoute(
    std::string_view path) noexcept {
    for (const auto& route : kProceduralRoomRoutes) {
        if (route.matches(path)) return &route;
    }
    return nullptr;
}

[[nodiscard]] inline bool isProceduralRoomRoute(std::string_view path) noexcept {
    return findProceduralRoomRoute(path) != nullptr;
}

[[nodiscard]] inline bool isProcedural2BFamilyUri(std::string_view path) noexcept {
    const auto* route = findProceduralRoomRoute(path);
    return route != nullptr && route->family == ProceduralRoomFamily::Procedural2B;
}

[[nodiscard]] inline bool isProcedural2AFamilyUri(std::string_view path) noexcept {
    const auto* route = findProceduralRoomRoute(path);
    return route != nullptr && route->family == ProceduralRoomFamily::Procedural2A;
}

inline void validateProceduralRoomSelections(const AppOptions& options) {
    for (const auto& route : kProceduralRoomRoutes) {
        route.validateSelection(options);
    }
}

[[nodiscard]] inline bool isExclusiveSingleRoomOption(std::string_view path) noexcept {
    const auto* route = findProceduralRoomRoute(path);
    return route != nullptr && route->exclusiveSingleRoomOption;
}

[[nodiscard]] inline bool isMultiWindowQuestAutomatedRoom(std::string_view path) noexcept {
    return isProcedural2BFamilyUri(path) || isExclusiveSingleRoomOption(path);
}

struct SceneAssetSelection {
    std::string roomAssetPath;   // empty selects DojoScene's procedural shell; kProceduralForestRoomUri selects Forest Lichtung
    std::string saberAssetPath;  // always required; DojoScene has its own fallback
    bool usesProceduralRoom = false;
    bool usesForestRoom = false;
};

inline SceneAssetSelection selectSceneAssets(const AppOptions& options) {
    SceneAssetSelection selection;
    selection.usesForestRoom =
        options.forestRoom || isProceduralForestRoomAssetPath(options.roomAsset);
    const bool explicitProceduralDojoUri =
        procedural::isProceduralDojoRoomUri(options.roomAsset);
    const ProceduralRoomRoute* procRoute = findProceduralRoomRoute(options.roomAsset);

    selection.usesProceduralRoom =
        options.proceduralRoom || selection.usesForestRoom ||
        explicitProceduralDojoUri || (procRoute != nullptr);

    if (procRoute != nullptr) {
        selection.roomAssetPath = procRoute->resolveUri(options.roomAsset);
    } else if (selection.usesForestRoom) {
        selection.roomAssetPath = std::string(
            options.forestAstraRoom ||
                    (!options.forestRoom && options.roomAsset == kProceduralForestAstraRoomUri)
                ? kProceduralForestAstraRoomUri
                : kProceduralForestRoomUri);
    } else if (explicitProceduralDojoUri) {
        selection.roomAssetPath = std::string(
            procedural::resolveProceduralDojoUriAlias(options.roomAsset));
    } else if (options.proceduralRoom) {
        selection.roomAssetPath = std::string{};
    } else {
        selection.roomAssetPath = options.roomAsset;
    }
    selection.saberAssetPath = options.saberAsset;
    return selection;
}

}  // namespace mdojo
