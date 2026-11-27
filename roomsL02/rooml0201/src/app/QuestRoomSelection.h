// Independent L02 room: rooml0201. Original room: room02s1.
#pragma once

// QuestRoomSelection — Table-driven Quest launch-token parsing, option pinning,
// and workload-identity projection (`QuestRoomSelection.h`).
//
// Shares `kProceduralRoomRoutes` from `SceneAssetSelection.h` and exposes
// `kQuestProc2BRoomRoutes` so CLI `--room=` selection, asset preflight, Quest
// intent parsing, and workload identity attribution never drift across
// Procedural 2A and Procedural 2B rooms.

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

#include "app/AppOptions.h"
#include "app/Room01sVariant.h"
#include "app/RoomL0201Variant.h"
#include "app/SceneAssetSelection.h"
#include "app/SceneWorkloadIdentity.h"
#include "assets/DojoAssetIdentity.h"
#include "render/DojoForestRoom.h"

namespace mdojo {

enum class QuestRoom {
    Room01,
    ForestAstra,
    Room01s,
    Room01s1,
    Room01s2,
    Room01s3,
    Room02s1,
    Room02s2,
    Room03a,
    Room03s2,
    Room03m,
    Room03x,
    Room03x2,
    Room04x1,
    Room03b,
    Room03b2,
    Room04b1,
    Room04b2,
    Room04a1,
    Room04b3,
};

struct FixedQuestRoomTokenRule {
    std::string_view token;
    QuestRoom room;
};

inline constexpr std::array<FixedQuestRoomTokenRule, 18> kFixedQuestRoomTokens{{
    {"room03s2",     QuestRoom::Room03s2},
    {kRoom03s2Uri,   QuestRoom::Room03s2},
    {"room04a1",     QuestRoom::Room04a1},
    {kRoom04a1Uri,   QuestRoom::Room04a1},
    {"room04x1",     QuestRoom::Room04x1},
    {"room03x2",     QuestRoom::Room03x2},
    {"room03x",      QuestRoom::Room03x},
    {"room03m",      QuestRoom::Room03m},
    {"room03a",      QuestRoom::Room03a},
    {"room01",       QuestRoom::Room01},
    {"room02s2",     QuestRoom::Room02s2},
    {"room02s1",     QuestRoom::Room02s1},
    {"rooml0201",    QuestRoom::Room02s1},
    {"room01s1",     QuestRoom::Room01s1},
    {"room01s2",     QuestRoom::Room01s2},
    {"room01s3",     QuestRoom::Room01s3},
    {"room01s",      QuestRoom::Room01s},
    {"forest-astra", QuestRoom::ForestAstra},
}};

struct QuestProc2BRoomRoute {
    QuestRoom room;
    std::string_view shortToken;
    std::string_view canonicalUri;
    const char* intentExtraName;
    const char* invalidRecipeError;
    bool (*matchesToken)(std::string_view) noexcept;
    bool (*isValidLaunchToken)(std::string_view) noexcept;
    void (*applySelection)(AppOptions&, std::string_view);
};

// Ordered from most specific suffix (`room04b3`, `room03b2`) to broadest (`room03b`).
inline constexpr std::array<QuestProc2BRoomRoute, 5> kQuestProc2BRoomRoutes{{
    {
        .room = QuestRoom::Room04b3,
        .shortToken = "room04b3",
        .canonicalUri = kRoom04B3CanonicalUri,
        .intentExtraName = "mdojoxr.room04b3Recipe",
        .invalidRecipeError = "invalid mdojoxr.room04b3Recipe",
        .matchesToken = &room04b3::isRoomToken,
        .isValidLaunchToken = &detail::isValidProc2BRecipeToken<room04b3::parse>,
        .applySelection = &applyRoom04B3Selection,
    },
    {
        .room = QuestRoom::Room04b2,
        .shortToken = "room04b2",
        .canonicalUri = kRoom04B2CanonicalUri,
        .intentExtraName = "mdojoxr.room04b2Recipe",
        .invalidRecipeError = "invalid mdojoxr.room04b2Recipe",
        .matchesToken = &room04b2::isRoomToken,
        .isValidLaunchToken = &detail::isValidProc2BRecipeToken<room04b2::parse>,
        .applySelection = &applyRoom04B2Selection,
    },
    {
        .room = QuestRoom::Room04b1,
        .shortToken = "room04b1",
        .canonicalUri = kRoom04B1CanonicalUri,
        .intentExtraName = "mdojoxr.room04b1Recipe",
        .invalidRecipeError = "invalid mdojoxr.room04b1Recipe",
        .matchesToken = &room04b1::isRoomToken,
        .isValidLaunchToken = &detail::isValidProc2BRecipeToken<room04b1::parse>,
        .applySelection = &applyRoom04B1Selection,
    },
    {
        .room = QuestRoom::Room03b2,
        .shortToken = "room03b2",
        .canonicalUri = kRoom03B2CanonicalUri,
        .intentExtraName = "mdojoxr.room03b2Recipe",
        .invalidRecipeError = "invalid mdojoxr.room03b2Recipe",
        .matchesToken = &room03b2::isRoomToken,
        .isValidLaunchToken = &detail::isValidProc2BRecipeToken<room03b2::parse>,
        .applySelection = &applyRoom03B2Selection,
    },
    {
        .room = QuestRoom::Room03b,
        .shortToken = "room03b",
        .canonicalUri = kRoom03BCanonicalUri,
        .intentExtraName = "mdojoxr.room03bRecipe",
        .invalidRecipeError = "invalid mdojoxr.room03bRecipe",
        .matchesToken = &room03b::isRoomToken,
        .isValidLaunchToken = &detail::isValidProc2BRecipeToken<room03b::parse>,
        .applySelection = &applyRoom03BSelection,
    },
}};

[[nodiscard]] inline const QuestProc2BRoomRoute* findQuestProc2BRoomRoute(
    QuestRoom room) noexcept {
    for (const auto& route : kQuestProc2BRoomRoutes) {
        if (route.room == room) return &route;
    }
    return nullptr;
}

[[nodiscard]] inline const QuestProc2BRoomRoute* findQuestProc2BRoomRouteByToken(
    std::string_view token) noexcept {
    for (const auto& route : kQuestProc2BRoomRoutes) {
        if (route.matchesToken(token)) return &route;
    }
    return nullptr;
}

[[nodiscard]] inline bool parseQuestRoom(std::string_view token, QuestRoom& room) noexcept {
    for (const auto& rule : kFixedQuestRoomTokens) {
        if (token == rule.token) {
            room = rule.room;
            return true;
        }
    }
    if (const auto* proc2b = findQuestProc2BRoomRouteByToken(token)) {
        if (!proc2b->isValidLaunchToken(token)) return false;
        room = proc2b->room;
        return true;
    }
    return false;
}

inline void applyQuestRoomSelection(AppOptions& options, QuestRoom room,
                                    std::string_view packagedRoom,
                                    std::string_view packagedRoom01s = {},
                                    std::string_view /*worldToken*/ = {}) {
    if (const auto* proc2b = findQuestProc2BRoomRoute(room)) {
        proc2b->applySelection(options, proc2b->canonicalUri);
        options.room01sRenderRecipe = Room01sRenderRecipe::Direct4;
        return;
    }
    switch (room) {
        case QuestRoom::Room01:
        case QuestRoom::Room02s1:
            applyRoomL0201Variant(options, "rooml0201");
            return;
        case QuestRoom::Room02s2:
            applyRoomL0201Variant(options, "room02s2");
            return;
        case QuestRoom::Room04a1: applyRoom04a1Selection(options, kRoom04a1Uri); return;
        case QuestRoom::Room03s2: applyRoom03s2Selection(options, kRoom03s2Uri); return;
        case QuestRoom::Room04x1: applyRoom04x1Selection(options, kRoom04x1Uri); return;
        case QuestRoom::Room03x2: applyRoom03x2Selection(options, kRoom03x2Uri); return;
        case QuestRoom::Room03x:  applyRoom03xSelection(options, kRoom03xUri);   return;
        case QuestRoom::Room03m:  applyRoom03mSelection(options, kRoom03mUri);   return;
        case QuestRoom::Room03a:  applyRoom03aSelection(options, kRoom03aUri);   return;
        default: break;
    }

    const bool room01s = room == QuestRoom::Room01s || room == QuestRoom::Room01s1 ||
                         room == QuestRoom::Room01s2 || room == QuestRoom::Room01s3;
    if (room01s && packagedRoom01s.empty())
        throw std::invalid_argument("Room 01s has no materialized package path");
    options.proceduralRoom = options.forestRoom = options.forestAstraRoom = false;
    options.roomAsset = room == QuestRoom::ForestAstra
        ? std::string(kProceduralForestAstraRoomUri)
        : std::string(room01s ? packagedRoom01s : packagedRoom);
}

[[nodiscard]] inline SceneWorkloadIdentity questSceneWorkloadIdentity(
    std::string_view selectedPath, const DojoSceneProfile& profile) {
    if (const auto* route = findProceduralRoomRoute(selectedPath)) {
        return {std::string(route->workloadId), std::nullopt};
    }
    if (selectedPath == kProceduralForestAstraRoomUri)
        return {"forest-astra", profile.astraBudget};
    if (procedural::isRoomL0201Family(selectedPath))
        return {std::string(procedural::rooml0201Name(selectedPath)), std::nullopt};
    if (profile.room01sPrototype3 && dojoRoomIsRoom01s(selectedPath))
        return {"room01s3", std::nullopt};
    if (const auto room = dojoBuiltinRoomIdentity(selectedPath); !room.empty())
        return {std::string(room), std::nullopt};
    return {};  // Unknown content cannot claim a known benchmark workload.
}

}  // namespace mdojo
