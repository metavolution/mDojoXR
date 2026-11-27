#pragma once

// QuestProceduralLaunchPolicy.h — Portable, Zero-JNI Quest Startup Admission Policy
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Android `NativeActivity` startup (`QuestAndroidMain.cpp`) runs inside `#ifdef __ANDROID__`
// and historically mixed JNI `Intent` string marshalling with multi-room boolean
// policy cascades (fixed-envelope `Procedural 2A` checks, 5-window automated trace
// admission, Mobile High detail pinning, and `Procedural 2B` recipe overrides).
//
// Extracting those pure value-level decisions into this platform-neutral header
// achieves two architectural goals:
//   1. `QuestAndroidMain.cpp` shrinks to thin JNI marshalling + declarative calls.
//   2. Every Quest startup admission rule is verified directly on Linux CPU by
//      host contract tests without requiring an Android NDK device run.
// ───────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <optional>
#include <string_view>

#include "app/QuestRoom03mLaunchPolicy.h"
#include "app/QuestRoomSelection.h"

namespace mdojo {

[[nodiscard]] constexpr bool isQuestProc2AFixedRoom(QuestRoom room) noexcept {
    switch (room) {
    case QuestRoom::Room03m:
    case QuestRoom::Room03x:
    case QuestRoom::Room03x2:
    case QuestRoom::Room04a1:
    case QuestRoom::Room03s2:
    case QuestRoom::Room04x1:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] inline bool isQuestMultiWindowAutomatedRoom(
    QuestRoom room, bool room05bFlow, bool room05cFlow) noexcept {
    return room05bFlow || room05cFlow || room == QuestRoom::Room03a ||
           findQuestProc2BRoomRoute(room) != nullptr ||
           isQuestProc2AFixedRoom(room);
}

// Maximum profile-window count supported when `mdojoxr.frameTrace=on` is requested
// during a bounded `automatedTest` launch (`std::nullopt` rejects `frameTrace=on`).
[[nodiscard]] inline std::optional<std::uint32_t> questFrameTraceWindowLimit(
    QuestRoom room, bool room05bFlow, bool room05cFlow) noexcept {
    if (isQuestMultiWindowAutomatedRoom(room, room05bFlow, room05cFlow)) {
        return 5u;
    }
    if (room == QuestRoom::Room02s2) {
        return 2u;
    }
    return std::nullopt;
}

[[nodiscard]] constexpr bool questPinsMobileHighDetail(
    QuestRoom room, std::string_view room01sVariant) noexcept {
    return isNamedRoom01sVariant(room01sVariant) ||
           room == QuestRoom::Room02s1 ||
           room == QuestRoom::Room02s2 ||
           room == QuestRoom::Room03a ||
           isQuestProc2AFixedRoom(room);
}

enum class QuestProc2AFixedSiblingRejection : std::uint8_t {
    None,
    EnvelopeConflict,
    DiagnosticWindows,
};

struct QuestProc2AFixedSiblingLaunchInput {
    GraphicsDetail detail = GraphicsDetail::High;
    bool invalidDetail = false;
    SceneTheme theme = SceneTheme::Off;
    bool invalidTheme = false;
    QuestEyeResolution eyeResolution = QuestEyeResolution::RoomDefault;
    bool invalidEyeResolution = false;
    float eyeScale = 1.0f;
    bool invalidEyeScale = false;
    float sceneScale = 1.0f;
    bool invalidSceneScale = false;
    GlowMode glowMode = kDefaultMobileGlowMode;
    bool invalidGlowMode = false;
    bool glowModeExplicit = false;
    Room01sRenderRecipe recipe = Room01sRenderRecipe::Auto;
    bool invalidRoom01sRecipe = false;
    Room01sContent content = Room01sContent::Reference;
    bool invalidRoom01sContent = false;
    Room01sGeometry geometry = Room01sGeometry::Imported;
    bool invalidRoom01sGeometry = false;
    bool directDitherEnabled = true;
    QuestFoveationMode foveation = QuestFoveationMode::Off;
    bool automatedTest = false;
    std::uint32_t profileWindows = 1;
    bool invalidProfileWindows = false;
};

[[nodiscard]] constexpr QuestProc2AFixedSiblingRejection checkQuestProc2AFixedSiblingLaunch(
    QuestRoom room, const QuestProc2AFixedSiblingLaunchInput& in) noexcept {
    if (room != QuestRoom::Room03x && room != QuestRoom::Room03x2 &&
        room != QuestRoom::Room04a1 && room != QuestRoom::Room03s2 &&
        room != QuestRoom::Room04x1) {
        return QuestProc2AFixedSiblingRejection::None;
    }

    const bool requiresPanelAndHalo =
        (room == QuestRoom::Room03x2 || room == QuestRoom::Room04a1 ||
         room == QuestRoom::Room03s2 || room == QuestRoom::Room04x1);
    const bool envelopeValid =
        !in.invalidDetail && in.detail == GraphicsDetail::High &&
        !in.invalidTheme && in.theme == SceneTheme::Off &&
        !in.invalidEyeResolution && !in.invalidRoom01sRecipe &&
        !in.invalidRoom01sContent && !in.invalidRoom01sGeometry &&
        !in.invalidEyeScale && !in.invalidSceneScale &&
        in.eyeScale == 1.0f && in.sceneScale == 1.0f &&
        in.directDitherEnabled && in.foveation == QuestFoveationMode::Off &&
        (in.recipe == Room01sRenderRecipe::Auto || in.recipe == Room01sRenderRecipe::Direct4) &&
        in.content == Room01sContent::Reference &&
        in.geometry == Room01sGeometry::Imported &&
        (!requiresPanelAndHalo ||
         (in.eyeResolution != QuestEyeResolution::RuntimeRecommended &&
          !in.invalidGlowMode &&
          (!in.glowModeExplicit || in.glowMode == GlowMode::ModeledHalo)));
    if (!envelopeValid) {
        return QuestProc2AFixedSiblingRejection::EnvelopeConflict;
    }

    if ((in.automatedTest || room == QuestRoom::Room04x1) &&
        (in.invalidProfileWindows ||
         (in.profileWindows != 1u && in.profileWindows != 2u && in.profileWindows != 5u))) {
        return QuestProc2AFixedSiblingRejection::DiagnosticWindows;
    }
    return QuestProc2AFixedSiblingRejection::None;
}

[[nodiscard]] inline std::optional<unsigned> findRoom03aVariantIndex(
    std::string_view name) noexcept {
    for (unsigned i = 0; i < kRoom03aVariants.size(); ++i) {
        if (kRoom03aVariants[i] == name) return i;
    }
    return std::nullopt;
}

}  // namespace mdojo
