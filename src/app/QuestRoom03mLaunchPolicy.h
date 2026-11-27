#pragma once

#include <cstdint>
#include <string_view>

#include "app/GraphicsQualityPolicy.h"
#include "app/QuestEyeResolutionPolicy.h"
#include "app/QuestFoveationPolicy.h"
#include "app/Room01sRenderRecipe.h"
#include "app/Room03mSelection.h"
#include "app/SceneThemeSelection.h"
#include "render/Room01sContent.h"
#include "render/Room01sGeometry.h"

namespace mdojo {

inline constexpr std::size_t kQuestRoom03mRecipeMaxBytes = 128;
static_assert([] {
    if (kRoom03mPanelStudyUri.size() > kQuestRoom03mRecipeMaxBytes ||
        kRoom03mPanelStudyReadableUri.size() > kQuestRoom03mRecipeMaxBytes) return false;
    for (auto uri : kRoom03mUris)
        if (uri.size() > kQuestRoom03mRecipeMaxBytes) return false;
    for (auto uri : kRoom03mStreamUris)
        if (uri.size() > kQuestRoom03mRecipeMaxBytes) return false;
    for (auto uri : kRoom03mCounterflowUris)
        if (uri.size() > kQuestRoom03mRecipeMaxBytes) return false;
    return true;
}(), "Room03m canonical URI exceeds Quest intent bound");

struct QuestRoom03mRecipeSelection {
    bool valid;
    // The view is owned by the shared static selection table, not the caller.
    std::string_view canonicalUri;
};

// A supplied extra is a full canonical URI and belongs only to Room03m.
// Keep absent, null/non-string, and empty extras distinct at the JNI boundary.
[[nodiscard]] constexpr QuestRoom03mRecipeSelection resolveQuestRoom03mRecipe(
    bool isRoom03m, bool present, bool isString, std::string_view value) noexcept {
    if (!present) return {true, kRoom03mUri};
    if (!isRoom03m || !isString) return {false, {}};
    const auto selection = lookupRoom03mSelection(value);
    if (!selection || selection->canonicalUri != value) return {false, {}};
    return {true, selection->canonicalUri};
}

// Parsed startup intent, before Room03m's selection pins its effective values.
// Auto and RoomDefault mean no conflicting explicit choice was made.
struct QuestRoom03mLaunchIntent {
    GraphicsDetail detail = GraphicsDetail::High;
    SceneTheme theme = SceneTheme::Off;
    QuestEyeResolution eyeResolution = QuestEyeResolution::RoomDefault;
    float eyeScale = 1.0f;
    float sceneScale = 1.0f;
    GlowMode glowMode = kDefaultMobileGlowMode;
    bool glowModeExplicit = false;
    Room01sRenderRecipe recipe = Room01sRenderRecipe::Auto;
    Room01sContent content = Room01sContent::Reference;
    Room01sGeometry geometry = Room01sGeometry::Imported;
    bool directDitherEnabled = true;
    QuestFoveationMode foveation = QuestFoveationMode::Off;
    bool automatedTest = false;
    std::uint32_t profileWindows = 1;
    bool invalidExtra = false;
    bool invalidProfileWindows = false;
};

[[nodiscard]] constexpr bool admitsQuestRoom03mLaunch(
    const QuestRoom03mLaunchIntent& intent) noexcept {
    return !intent.invalidExtra && intent.detail == GraphicsDetail::High &&
        intent.theme == SceneTheme::Off &&
        (intent.eyeResolution == QuestEyeResolution::RoomDefault ||
         intent.eyeResolution == QuestEyeResolution::Quest3Panel) &&
        intent.eyeScale == 1.0f && intent.sceneScale == 1.0f &&
        (!intent.glowModeExplicit || intent.glowMode == GlowMode::ModeledHalo) &&
        (intent.recipe == Room01sRenderRecipe::Auto ||
         intent.recipe == Room01sRenderRecipe::Direct4) &&
        intent.content == Room01sContent::Reference &&
        intent.geometry == Room01sGeometry::Imported &&
        intent.directDitherEnabled && intent.foveation == QuestFoveationMode::Off &&
        (!intent.automatedTest || (!intent.invalidProfileWindows &&
          (intent.profileWindows == 1 || intent.profileWindows == 2 ||
           intent.profileWindows == 5)));
}

}  // namespace mdojo
