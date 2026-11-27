#pragma once

// QuestLaunchIntentDecoder.h — Portable, Zero-JNI Quest Startup Intent Decoder
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Android `NativeActivity` startup previously mixed JNI `Intent` reflection
// with a monolithic 65-enumerator switch/cascade inside `QuestAndroidMain.cpp`.
//
// Separating string-extra decoding into this platform-neutral header gives:
//   1. A tiny JNI boundary (`QuestAndroidMain.cpp` only queries Android Intent
//      strings and guards JNI local refs/exceptions).
//   2. Small, self-contained domain decoders (`research/comfort`, `room/recipes`,
//      `display/quality`, `diagnostics/automation`) with shallow control flow.
//   3. Direct Linux CPU contract testability of every launch & rejection rule.
// ───────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "app/GfxProfileSeries.h"
#include "app/QuestAutomationIdentity.h"
#include "app/QuestDiagnosticView.h"
#include "app/QuestFoveationPolicy.h"
#include "app/QuestProceduralLaunchPolicy.h"
#include "app/QuestRoom03mLaunchPolicy.h"
#include "app/QuestRoom05bLaunchPolicy.h"
#include "app/QuestRoom05cLaunchPolicy.h"
#include "app/QuestRoomSelection.h"
#include "app/Room04a1Selection.h"
#include "app/SceneAssetSelection.h"
#include "render/MeleeDroneGlow.h"

namespace mdojo {

inline constexpr const char* kQuestResearchExerciseIntentExtra = "mdojoxr.basicResearchExercise";
inline constexpr const char* kQuestMeleeGlowIntentExtra = "mdojoxr.meleeGlow";
inline constexpr const char* kQuestGfxProfileIntentExtra = "mdojoxr.gfxProfile";
inline constexpr const char* kQuestGraphicsDetailIntentExtra = "mdojoxr.graphicsDetail";
inline constexpr const char* kQuestSceneThemeIntentExtra = "mdojoxr.sceneTheme";
inline constexpr const char* kQuestEyeResolutionIntentExtra = "mdojoxr.eyeResolution";
inline constexpr const char* kQuestEyeScaleIntentExtra = "mdojoxr.eyeScale";
inline constexpr const char* kQuestSceneScaleIntentExtra = "mdojoxr.sceneScale";
inline constexpr const char* kQuestRoomIntentExtra = "mdojoxr.room";
inline constexpr const char* kQuestRoom03mRecipeIntentExtra = "mdojoxr.room03mRecipe";
inline constexpr const char* kQuestRoom05cRecipeIntentExtra = "mdojoxr.room05cRecipe";
inline constexpr const char* kQuestGlowModeIntentExtra = "mdojoxr.glowMode";
inline constexpr const char* kQuestRoom01sRenderIntentExtra = "mdojoxr.room01sRender";
inline constexpr const char* kQuestRoom01sContentIntentExtra = "mdojoxr.room01sContent";
inline constexpr const char* kQuestRoom01sGeometryIntentExtra = "mdojoxr.room01sGeometry";
inline constexpr const char* kQuestRoom01sDitherIntentExtra = "mdojoxr.room01sDither";
inline constexpr const char* kQuestDiagnosticViewIntentExtra = "mdojoxr.diagnosticView";
inline constexpr const char* kQuestFrameTraceIntentExtra = "mdojoxr.frameTrace";
inline constexpr const char* kQuestLiveFrameTraceIntentExtra = "mdojoxr.liveFrameTrace";
inline constexpr const char* kQuestXrFoveationIntentExtra = "mdojoxr.xrFoveation";
inline constexpr const char* kQuestXrRefreshHzIntentExtra = "mdojoxr.xrRefreshHz";
inline constexpr const char* kQuestAutomatedTestIntentExtra = "mdojoxr.automatedTest";
inline constexpr const char* kQuestRunSecondsIntentExtra = "mdojoxr.runSeconds";
inline constexpr const char* kQuestProfileWindowsIntentExtra = "mdojoxr.profileWindows";
inline constexpr const char* kQuestCaptureAfterSecondsIntentExtra = "mdojoxr.captureAfterSeconds";
inline constexpr const char* kQuestRunTokenIntentExtra = "mdojoxr.runToken";
inline constexpr const char* kQuestRoom03aRecipeIntentExtra = "mdojoxr.room03aRecipe";

inline constexpr std::size_t kQuestShortTokenMaxBytes = 16;
inline constexpr std::size_t kQuestAutomationRunTokenHexDigits = 32;

enum class QuestResearchLaunch : std::uint8_t { Deflection, Melee, Mixed, Invalid };

struct QuestLaunchPreferences {
    QuestResearchLaunch research = QuestResearchLaunch::Deflection;
    MeleeGlowComfort glow = MeleeGlowComfort::Normal;
    bool invalidGlow = false;
    GfxProfileMode gfxProfile = GfxProfileMode::Off;
    bool invalidProfile = false;
    GraphicsDetail detail = GraphicsDetail::High;
    bool invalidDetail = false;
    bool automatedTest = false;
    std::uint32_t runSeconds = 0;
    std::uint32_t captureAfterSeconds = 0;
    bool invalidCaptureAfterSeconds = false;
    bool invalidRunSeconds = false;
    bool frameTrace = false;
    bool invalidFrameTrace = false;
    bool liveFrameTrace = false;
    bool invalidLiveFrameTrace = false;
    QuestDiagnosticView diagnosticView = QuestDiagnosticView::Legacy;
    bool invalidDiagnosticView = false;
    std::uint32_t profileWindows = 1;
    bool invalidRoom03xProfileWindows = false;
    QuestAutomationRunToken automationRunToken{};
    bool invalidAutomationRunToken = false;
    SceneTheme theme = SceneTheme::Off;
    bool invalidTheme = false;
    QuestEyeResolution eyeResolution = QuestEyeResolution::RoomDefault;
    bool invalidEyeResolution = false;
    float eyeScale = 1.0f;
    bool invalidEyeScale = false;
    float sceneScale = 1.0f;
    bool invalidSceneScale = false;
    QuestRoom room = QuestRoom::Room01;
    bool invalidRoom = false;
    std::string_view room03mRecipe = kRoom03mUri;
    bool invalidRoom03mRecipe = false;
    bool room05bFlow = false;
    std::string room05bRecipe;
    bool room05cFlow = false;
    bool invalidRoom05cRecipe = false;
    std::array<char, kQuestRoom05cRecipeMaxBytes + 1> room05cSelector{};
    std::string room05cRecipe;
    unsigned room03aVariant = 1; // zen-v1
    bool invalidRoom03aVariant = false;
    std::array<char, room03b::kMaxRecipeLength + 1> room03bRecipe{};
    bool invalidRoom03bRecipe = false;
    GlowMode glowMode = kDefaultMobileGlowMode;
    bool invalidGlowMode = false;
    bool glowModeExplicit = false;
    Room01sRenderRecipe room01sRecipe = Room01sRenderRecipe::Auto;
    bool invalidRoom01sRecipe = false;
    Room01sContent room01sContent = Room01sContent::Reference;
    bool invalidRoom01sContent = false;
    Room01sGeometry room01sGeometry = Room01sGeometry::Imported;
    bool invalidRoom01sGeometry = false;
    bool directDitherEnabled = true;
    bool invalidRoom01sDither = false;
    QuestFoveationMode xrFoveation = QuestFoveationMode::Off;
    bool xrFoveationExplicit = false;
    bool invalidXrFoveation = false;
    float xrRefreshHz = 0.0f;
    bool xrRefreshAuto = false;
    bool invalidXrRefreshHz = false;
};

[[nodiscard]] constexpr QuestLaunchPreferences failedQuestLaunchPreferences(
    bool automatedTest = false) noexcept {
    QuestLaunchPreferences out{};
    out.research = QuestResearchLaunch::Invalid;
    out.invalidProfile = true;
    out.invalidRoom = true;
    out.automatedTest = automatedTest;
    out.invalidAutomationRunToken = automatedTest;
    return out;
}

struct QuestExtraQueryStatus {
    bool transportFailed = false;
    bool present = false;
    bool isString = false;
    bool withinMaxBytes = true;
};

namespace detail {

[[nodiscard]] constexpr bool isRoom03mFixedExtraName(std::string_view extra) noexcept {
    return extra == kQuestGraphicsDetailIntentExtra ||
           extra == kQuestSceneThemeIntentExtra ||
           extra == kQuestEyeResolutionIntentExtra ||
           extra == kQuestEyeScaleIntentExtra ||
           extra == kQuestSceneScaleIntentExtra ||
           extra == kQuestGlowModeIntentExtra ||
           extra == kQuestRoom01sRenderIntentExtra ||
           extra == kQuestRoom01sContentIntentExtra ||
           extra == kQuestRoom01sGeometryIntentExtra ||
           extra == kQuestRoom01sDitherIntentExtra ||
           extra == kQuestXrFoveationIntentExtra ||
           extra == kQuestProfileWindowsIntentExtra;
}

enum class ShortExtraResult : std::uint8_t {
    Missing,
    Value,
    Invalid,
    TransportFailed,
};

template <typename ExtraInspector, typename OnValue>
[[nodiscard]] ShortExtraResult queryShortTokenExtra(
    ExtraInspector& inspect, QuestRoom activeRoom, const char* extraName,
    OnValue&& onValue) noexcept {
    bool matchedValidString = false;
    std::string_view captured{};
    const QuestExtraQueryStatus status = inspect(
        extraName, kQuestShortTokenMaxBytes,
        [&](bool present, bool isString, std::string_view value) noexcept {
            if (present && isString) {
                matchedValidString = true;
                captured = value;
            }
        });
    if (status.transportFailed) return ShortExtraResult::TransportFailed;
    if (!status.withinMaxBytes) return ShortExtraResult::Invalid;
    if (!status.present || !status.isString) {
        if (status.present && activeRoom == QuestRoom::Room03m &&
            isRoom03mFixedExtraName(extraName)) {
            return ShortExtraResult::Invalid;
        }
        return ShortExtraResult::Missing;
    }
    if (!matchedValidString) return ShortExtraResult::Invalid;
    return onValue(captured) ? ShortExtraResult::Value : ShortExtraResult::Invalid;
}

template <typename ExtraInspector>
[[nodiscard]] bool decodeQuestResearchAndComfort(
    ExtraInspector& inspect, QuestLaunchPreferences& out) noexcept {
    const auto researchStatus = queryShortTokenExtra(
        inspect, out.room, kQuestResearchExerciseIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "melee") {
                out.research = QuestResearchLaunch::Melee;
                return true;
            }
            if (token == "mixed") {
                out.research = QuestResearchLaunch::Mixed;
                return true;
            }
            return token == "deflection" || token == "off";
        });
    if (researchStatus == ShortExtraResult::TransportFailed) return false;
    if (researchStatus == ShortExtraResult::Invalid) out.research = QuestResearchLaunch::Invalid;

    const auto glowStatus = queryShortTokenExtra(
        inspect, out.room, kQuestMeleeGlowIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "comfort") {
                out.glow = MeleeGlowComfort::Reduced;
                return true;
            }
            return token == "normal";
        });
    if (glowStatus == ShortExtraResult::TransportFailed) return false;
    if (glowStatus == ShortExtraResult::Invalid) out.invalidGlow = true;

    const auto profileStatus = queryShortTokenExtra(
        inspect, out.room, kQuestGfxProfileIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "room01") return parseGfxProfileMode("room01", out.gfxProfile);
            return token == "off";
        });
    if (profileStatus == ShortExtraResult::TransportFailed) return false;
    if (profileStatus == ShortExtraResult::Invalid) out.invalidProfile = true;

    return true;
}

template <typename ExtraInspector>
[[nodiscard]] bool decodeRoomToken(std::string_view token, QuestLaunchPreferences& out) noexcept {
    if (room05b::isRoomToken(token)) {
        try {
            auto selection = resolveQuestRoom05bLaunch(token, false);
            if (!selection.valid || !selection.selected) return false;
            out.room05bRecipe = std::move(selection.canonicalUri);
            out.room05bFlow = true;
            return true;
        } catch (...) {
            return false;
        }
    }
    if (room05c::isRoomToken(token)) {
        try {
            if (!room05c::parse(token).has_value() ||
                token.size() >= out.room05cSelector.size()) {
                return false;
            }
            std::copy(token.begin(), token.end(), out.room05cSelector.begin());
            out.room05cSelector[token.size()] = '\0';
            out.room05cFlow = true;
            return true;
        } catch (...) {
            return false;
        }
    }
    if (const auto* proc2b = findQuestProc2BRoomRouteByToken(token)) {
        if (token.size() > room03b::kMaxRecipeLength || !proc2b->isValidLaunchToken(token)) {
            return false;
        }
        std::copy(token.begin(), token.end(), out.room03bRecipe.begin());
        out.room03bRecipe[token.size()] = '\0';
        out.room = proc2b->room;
        return true;
    }

    constexpr std::size_t kMaxFixedUriBytes =
        std::max({kRoom03s2Uri.size(), kRoom04x1Uri.size(), kRoom04a1Uri.size()});
    if (token.size() > kMaxFixedUriBytes) return false;
    if (token.size() > kQuestShortTokenMaxBytes &&
        token != kRoom03s2Uri &&
        token != kRoom04x1Uri &&
        token != kRoom04a1Uri &&
        token != kRoom03BCanonicalUri) {
        return false;
    }
    if (token == "room05c-flow") {
        out.room05cFlow = true;
        return true;
    }
    if (token == kRoom04x1Uri) {
        out.room = QuestRoom::Room04x1;
        return true;
    }
    if (token == kRoom03BCanonicalUri) {
        out.room = QuestRoom::Room03b;
        return true;
    }
    return parseQuestRoom(token, out.room);
}

template <typename ExtraInspector>
[[nodiscard]] bool decodeQuestRoomAndRecipes(
    ExtraInspector& inspect, QuestLaunchPreferences& out) noexcept {
    constexpr std::size_t kMaxRoomTokenBytes = std::max(room03b::kMaxRecipeLength, std::size_t{512});
    const auto roomStatus = inspect(
        kQuestRoomIntentExtra, kMaxRoomTokenBytes,
        [&](bool present, bool isString, std::string_view token) noexcept {
            if (!present || !isString) return;
            if (!decodeRoomToken<ExtraInspector>(token, out)) out.invalidRoom = true;
        });
    if (roomStatus.transportFailed) return false;
    if (!roomStatus.withinMaxBytes) out.invalidRoom = true;

    const auto selector = !out.room05cFlow
        ? std::string_view{}
        : (out.room05cSelector[0] != '\0'
            ? std::string_view(out.room05cSelector.data())
            : kQuestRoom05cFlowSelector);
    out.invalidRoom05cRecipe = true;
    const auto room05cStatus = inspect(
        kQuestRoom05cRecipeIntentExtra, kQuestRoom05cRecipeMaxBytes,
        [&](bool present, bool isString, std::string_view extraValue) noexcept {
            try {
                auto selection = resolveQuestRoom05cLaunch(selector, present, isString, extraValue);
                out.invalidRoom05cRecipe = !selection.valid;
                out.room05cRecipe = std::move(selection.canonicalUri);
            } catch (...) {
                out.invalidRoom05cRecipe = true;
            }
        });
    if (room05cStatus.transportFailed) return false;

    const auto room03mStatus = inspect(
        kQuestRoom03mRecipeIntentExtra, kQuestRoom03mRecipeMaxBytes,
        [&](bool present, bool isString, std::string_view extraValue) noexcept {
            const auto selection = resolveQuestRoom03mRecipe(
                out.room == QuestRoom::Room03m, present, isString, extraValue);
            out.invalidRoom03mRecipe = !selection.valid;
            if (selection.valid) out.room03mRecipe = selection.canonicalUri;
        });
    if (room03mStatus.transportFailed) return false;
    if (!room03mStatus.withinMaxBytes) out.invalidRoom03mRecipe = true;

    if (out.room == QuestRoom::Room03a) {
        const auto room03aStatus = inspect(
            kQuestRoom03aRecipeIntentExtra, 32,
            [&](bool present, bool isString, std::string_view extraValue) noexcept {
                if (!present) return;
                if (!isString) {
                    out.invalidRoom03aVariant = true;
                    return;
                }
                if (const auto idx = findRoom03aVariantIndex(extraValue)) {
                    out.room03aVariant = *idx;
                    out.invalidRoom03aVariant = false;
                } else {
                    out.invalidRoom03aVariant = true;
                }
            });
        if (room03aStatus.transportFailed || !room03aStatus.withinMaxBytes) return false;
    }

    if (const auto* proc2b = findQuestProc2BRoomRoute(out.room)) {
        const auto proc2bStatus = inspect(
            proc2b->intentExtraName, room03b::kMaxRecipeLength,
            [&](bool present, bool isString, std::string_view extraValue) noexcept {
                if (!present) return;
                if (!isString || !proc2b->isValidLaunchToken(extraValue)) {
                    out.invalidRoom03bRecipe = true;
                    return;
                }
                std::copy(extraValue.begin(), extraValue.end(), out.room03bRecipe.begin());
                out.room03bRecipe[extraValue.size()] = '\0';
            });
        if (proc2bStatus.transportFailed || !proc2bStatus.withinMaxBytes) return false;
    }

    return true;
}

template <typename ExtraInspector>
[[nodiscard]] bool decodeQuestDisplayAndQuality(
    ExtraInspector& inspect, QuestLaunchPreferences& out) noexcept {
    const auto detailStatus = queryShortTokenExtra(
        inspect, out.room, kQuestGraphicsDetailIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "low") { out.detail = GraphicsDetail::Low; return true; }
            if (token == "medium") { out.detail = GraphicsDetail::Medium; return true; }
            if (token == "high") { out.detail = GraphicsDetail::High; return true; }
            return false;
        });
    if (detailStatus == ShortExtraResult::TransportFailed) return false;
    if (detailStatus == ShortExtraResult::Invalid) out.invalidDetail = true;

    const auto themeStatus = queryShortTokenExtra(
        inspect, out.room, kQuestSceneThemeIntentExtra,
        [&](std::string_view token) noexcept {
            return parseSceneTheme(token, out.theme);
        });
    if (themeStatus == ShortExtraResult::TransportFailed) return false;
    if (themeStatus == ShortExtraResult::Invalid) out.invalidTheme = true;

    const auto eyeResStatus = queryShortTokenExtra(
        inspect, out.room, kQuestEyeResolutionIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "panel") {
                out.eyeResolution = QuestEyeResolution::Quest3Panel;
                return true;
            }
            if (token == "recommended") {
                out.eyeResolution = QuestEyeResolution::RuntimeRecommended;
                return true;
            }
            return false;
        });
    if (eyeResStatus == ShortExtraResult::TransportFailed) return false;
    if (eyeResStatus == ShortExtraResult::Invalid) out.invalidEyeResolution = true;

    const auto decodeScale = [&](const char* extra, float& dest, bool& invalidFlag) noexcept {
        const auto s = queryShortTokenExtra(inspect, out.room, extra, [&](std::string_view t) noexcept {
            if (t == "0.75") { dest = 0.75f; return true; }
            if (t == "0.5") { dest = 0.5f; return true; }
            return t == "native";
        });
        if (s == ShortExtraResult::TransportFailed) return false;
        if (s == ShortExtraResult::Invalid) invalidFlag = true;
        return true;
    };
    if (!decodeScale(kQuestEyeScaleIntentExtra, out.eyeScale, out.invalidEyeScale)) return false;
    if (!decodeScale(kQuestSceneScaleIntentExtra, out.sceneScale, out.invalidSceneScale)) return false;

    const auto glowStatus = queryShortTokenExtra(
        inspect, out.room, kQuestGlowModeIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "halo") { out.glowMode = GlowMode::ModeledHalo; return true; }
            if (token == "bloom") { out.glowMode = GlowMode::ScreenSpaceBloom; return true; }
            return false;
        });
    if (glowStatus == ShortExtraResult::TransportFailed) return false;
    out.glowModeExplicit = glowStatus != ShortExtraResult::Missing;
    if (glowStatus == ShortExtraResult::Invalid) out.invalidGlowMode = true;

    const auto renderStatus = queryShortTokenExtra(
        inspect, out.room, kQuestRoom01sRenderIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "composite-fxaa") {
                out.room01sRecipe = Room01sRenderRecipe::CompositeFxaa; return true;
            }
            if (token == "direct2") {
                out.room01sRecipe = Room01sRenderRecipe::Direct2; return true;
            }
            if (token == "direct4") {
                out.room01sRecipe = Room01sRenderRecipe::Direct4; return true;
            }
            return token == "auto";
        });
    if (renderStatus == ShortExtraResult::TransportFailed) return false;
    if (renderStatus == ShortExtraResult::Invalid) out.invalidRoom01sRecipe = true;

    const auto contentStatus = queryShortTokenExtra(
        inspect, out.room, kQuestRoom01sContentIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "lean") { out.room01sContent = Room01sContent::Lean; return true; }
            return token == "reference";
        });
    if (contentStatus == ShortExtraResult::TransportFailed) return false;
    if (contentStatus == ShortExtraResult::Invalid) out.invalidRoom01sContent = true;

    const auto geomStatus = queryShortTokenExtra(
        inspect, out.room, kQuestRoom01sGeometryIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "shell-v1") { out.room01sGeometry = Room01sGeometry::ShellV1; return true; }
            return token == "imported";
        });
    if (geomStatus == ShortExtraResult::TransportFailed) return false;
    if (geomStatus == ShortExtraResult::Invalid) out.invalidRoom01sGeometry = true;

    const auto ditherStatus = queryShortTokenExtra(
        inspect, out.room, kQuestRoom01sDitherIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "off") { out.directDitherEnabled = false; return true; }
            return token == "on";
        });
    if (ditherStatus == ShortExtraResult::TransportFailed) return false;
    if (ditherStatus == ShortExtraResult::Invalid) out.invalidRoom01sDither = true;

    const auto fovStatus = queryShortTokenExtra(
        inspect, out.room, kQuestXrFoveationIntentExtra,
        [&](std::string_view token) noexcept {
            return parseQuestFoveationMode(token, out.xrFoveation);
        });
    if (fovStatus == ShortExtraResult::TransportFailed) return false;
    out.xrFoveationExplicit = (fovStatus != ShortExtraResult::Missing);
    if (fovStatus == ShortExtraResult::Invalid) out.invalidXrFoveation = true;

    const auto refreshStatus = queryShortTokenExtra(
        inspect, out.room, kQuestXrRefreshHzIntentExtra,
        [&](std::string_view token) noexcept {
            if (token == "0" || token == "default") { out.xrRefreshHz = 0.0f; out.xrRefreshAuto = false; return true; }
            if (token == "auto") { out.xrRefreshHz = 0.0f; out.xrRefreshAuto = true; return true; }
            if (token == "72") { out.xrRefreshHz = 72.0f; out.xrRefreshAuto = false; return true; }
            if (token == "80") { out.xrRefreshHz = 80.0f; out.xrRefreshAuto = false; return true; }
            if (token == "90") { out.xrRefreshHz = 90.0f; out.xrRefreshAuto = false; return true; }
            if (token == "120") { out.xrRefreshHz = 120.0f; out.xrRefreshAuto = false; return true; }
            return false;
        });
    if (refreshStatus == ShortExtraResult::TransportFailed) return false;
    if (refreshStatus == ShortExtraResult::Invalid) out.invalidXrRefreshHz = true;

    return true;
}

template <typename ExtraInspector>
[[nodiscard]] bool decodeQuestDiagnosticsAndAutomation(
    ExtraInspector& inspect, QuestLaunchPreferences& out) noexcept {
    const auto decodeOnOff = [&](const char* extra, bool& flag, bool& invalidFlag) noexcept {
        const auto s = queryShortTokenExtra(inspect, out.room, extra, [&](std::string_view t) noexcept {
            if (t == "on") { flag = true; return true; }
            return t == "off";
        });
        if (s == ShortExtraResult::TransportFailed) return false;
        if (s == ShortExtraResult::Invalid) invalidFlag = true;
        return true;
    };
    if (!decodeOnOff(kQuestFrameTraceIntentExtra, out.frameTrace, out.invalidFrameTrace)) return false;
    if (!decodeOnOff(kQuestLiveFrameTraceIntentExtra, out.liveFrameTrace, out.invalidLiveFrameTrace)) {
        return false;
    }

    const auto diagStatus = queryShortTokenExtra(
        inspect, out.room, kQuestDiagnosticViewIntentExtra,
        [&](std::string_view t) noexcept {
            if (t == "legacy") return true;
            if (t == "ceiling") { out.diagnosticView = QuestDiagnosticView::Ceiling; return true; }
            if (t == "floor") { out.diagnosticView = QuestDiagnosticView::Floor; return true; }
            if (t == "botany") { out.diagnosticView = QuestDiagnosticView::Botany; return true; }
            if (t == "emission") { out.diagnosticView = QuestDiagnosticView::Emission; return true; }
            if (t == "front") { out.diagnosticView = QuestDiagnosticView::Front; return true; }
            if (t == "rear") { out.diagnosticView = QuestDiagnosticView::Rear; return true; }
            if (t == "left") { out.diagnosticView = QuestDiagnosticView::Left; return true; }
            if (t == "right") { out.diagnosticView = QuestDiagnosticView::Right; return true; }
            return false;
        });
    if (diagStatus == ShortExtraResult::TransportFailed) return false;
    if (diagStatus == ShortExtraResult::Invalid) out.invalidDiagnosticView = true;

    const auto autoStatus = queryShortTokenExtra(
        inspect, out.room, kQuestAutomatedTestIntentExtra,
        [&](std::string_view t) noexcept {
            if (t == "basic") { out.automatedTest = true; return true; }
            return true;
        });
    if (autoStatus == ShortExtraResult::TransportFailed) return false;

    const auto runSecondsStatus = inspect(
        kQuestRunSecondsIntentExtra, kQuestShortTokenMaxBytes,
        [&](bool present, bool isString, std::string_view t) noexcept {
            if (!present) return;
            if (!isString) {
                out.invalidRunSeconds = true;
                return;
            }
            if (t == "7") out.runSeconds = 7;
            else if (t == "30") out.runSeconds = 30;
            else if (t == "60") out.runSeconds = 60;
            else out.invalidRunSeconds = true;
        });
    if (runSecondsStatus.transportFailed) return false;
    if (!runSecondsStatus.withinMaxBytes) out.invalidRunSeconds = true;

    if (out.automatedTest || out.room == QuestRoom::Room04x1) {
        const auto winStatus = queryShortTokenExtra(
            inspect, out.room, kQuestProfileWindowsIntentExtra,
            [&](std::string_view t) noexcept {
                if (t == "2") { out.profileWindows = 2; return true; }
                if (t == "5") {
                    if (isQuestMultiWindowAutomatedRoom(out.room, out.room05bFlow, out.room05cFlow)) {
                        out.profileWindows = 5;
                    }
                    return true;
                }
                if (t == "40") {
                    out.profileWindows = 40;
                    return !isQuestProc2AFixedRoom(out.room);
                }
                return t == "1";
            });
        if (winStatus == ShortExtraResult::TransportFailed) return false;
        if (winStatus == ShortExtraResult::Invalid && isQuestProc2AFixedRoom(out.room)) {
            out.invalidRoom03xProfileWindows = true;
        }
    }

    const auto captureStatus = inspect(
        kQuestCaptureAfterSecondsIntentExtra, kQuestShortTokenMaxBytes,
        [&](bool present, bool isString, std::string_view t) noexcept {
            if (!present) return;
            if (isString && t == "5") out.captureAfterSeconds = 5;
            else if (isString && t == "10") out.captureAfterSeconds = 10;
            else out.invalidCaptureAfterSeconds = true;
        });
    if (captureStatus.transportFailed) return false;
    if (!captureStatus.withinMaxBytes) out.invalidCaptureAfterSeconds = true;

    if (out.automatedTest || out.liveFrameTrace) {
        out.invalidAutomationRunToken = true;
        const auto tokenStatus = inspect(
            kQuestRunTokenIntentExtra, kQuestAutomationRunTokenHexDigits,
            [&](bool present, bool isString, std::string_view token) noexcept {
                if (present && isString && token.size() == kQuestAutomationRunTokenHexDigits) {
                    out.invalidAutomationRunToken =
                        !tryCopyQuestAutomationRunToken(token, out.automationRunToken);
                }
            });
        if (tokenStatus.transportFailed) return false;
    }

    return true;
}

}  // namespace detail

template <typename ExtraInspector>
[[nodiscard]] QuestLaunchPreferences decodeQuestLaunchPreferences(
    ExtraInspector&& inspect) noexcept {
    QuestLaunchPreferences out{};
    if (!detail::decodeQuestResearchAndComfort(inspect, out)) {
        return failedQuestLaunchPreferences(out.automatedTest);
    }
    if (!detail::decodeQuestRoomAndRecipes(inspect, out)) {
        return failedQuestLaunchPreferences(out.automatedTest);
    }
    if (!detail::decodeQuestDisplayAndQuality(inspect, out)) {
        return failedQuestLaunchPreferences(out.automatedTest);
    }
    if (!detail::decodeQuestDiagnosticsAndAutomation(inspect, out)) {
        return failedQuestLaunchPreferences(out.automatedTest);
    }
    return out;
}

}  // namespace mdojo
