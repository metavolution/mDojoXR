// Independent L01 room: rooml0201. Original room: room02s1.
#include "app/AppOptions.h"
#include "app/SceneAssetSelection.h"
#include "app/Room01sVariant.h"
#include "app/RoomL0201Variant.h"
#include "app/BasicResearchExerciseSelection.h"

#include <cerrno>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <system_error>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mdojo {

namespace {

constexpr std::string_view kRoomAssetRel = "gltf/room01-complete.glb";
constexpr std::string_view kSaberAssetRel = "gltf/obi_wans_light_saber.glb";

bool startsWith(std::string_view value, std::string_view prefix) {
    return value.substr(0, prefix.size()) == prefix;
}

// Command-line values enter before any renderer/tracking setup, so reject
// malformed or overflowing counts here instead of letting atoi() silently
// turn them into zero. Keeping the previous value preserves left-to-right
// flag semantics: an invalid later override cannot disable a valid choice.
bool parseNonNegativeInt(std::string_view text, int& out, const char* flag) {
    int value = 0;
    const char* const first = text.data();
    const char* const last = first + text.size();
    const auto [end, error] = std::from_chars(first, last, value);
    if (error != std::errc{} || end != last || value < 0) {
        std::fprintf(stderr, "[mdojoxr] ignoring invalid %s value: %.*s\n",
                     flag, static_cast<int>(text.size()), text.data());
        return false;
    }
    out = value;
    return true;
}

int parseTimedTestSeconds(std::string_view text) {
    int value=0;
    const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    if(error!=std::errc{} || end!=text.data()+text.size() || value<1 || value>60)
        throw std::invalid_argument("timed desktop test seconds must be integers in [1,60]");
    return value;
}

bool parsePositiveFloat(std::string_view text, float& out, const char* flag) {
    // strtof is used instead of locale-sensitive stream extraction. Copying a
    // CLI token is startup-only work and keeps the parser compatible with C++
    // standard-library implementations whose floating from_chars coverage is
    // still uneven.
    const std::string valueText(text);
    char* end = nullptr;
    errno = 0;
    const float value = std::strtof(valueText.c_str(), &end);
    if (errno == ERANGE || end != valueText.c_str() + valueText.size() ||
        !std::isfinite(value) || value <= 0.0f) {
        std::fprintf(stderr, "[mdojoxr] ignoring invalid %s value: %.*s\n",
                     flag, static_cast<int>(text.size()), text.data());
        return false;
    }
    out = value;
    return true;
}

bool parseRecordingPolicy(std::string_view text, RecordingPolicy& out) {
    if (text == "disabled") {
        out = RecordingPolicy::Disabled;
        return true;
    }
    if (text == "best-effort") {
        out = RecordingPolicy::BestEffort;
        return true;
    }
    if (text == "required") {
        out = RecordingPolicy::Required;
        return true;
    }
    std::fprintf(stderr,
                 "[mdojoxr] ignoring invalid --recording value: %.*s "
                 "(use disabled|best-effort|required)\n",
                 static_cast<int>(text.size()), text.data());
    return false;
}

std::string joinAssetPath(const std::string& root, std::string_view relative) {
    if (root.empty()) return std::string(relative);
    if (relative.empty()) return root;
    if (relative.front() == '/') return std::string(relative);
    if (root.back() == '/') return root + std::string(relative);
    return root + "/" + std::string(relative);
}

// Parse-time-only state: which asset paths the user set explicitly, so the
// post-loop default-fill (below) knows not to overwrite them. Kept out of
// AppOptions itself — it's a parsing detail, not part of the runtime contract.
struct ParseState {
    AppOptions& o;
    bool roomExplicit  = false;
    bool roomOptionSeen = false;
    bool room03xSelected = false;
    unsigned roomArgumentCount = 0;
    bool bundleSeen = false, bundleShaSeen = false;
    std::string_view bundlePath, bundleSha;
    bool saberExplicit = false;
    bool timedDurationSeen = false, timedCaptureSeen = false;
    bool testViewSeen = false;
    bool timedFixedControlSeen = false, timedXrSeen = false, timedReplaySeen = false;
    bool timedMockSeen = false, timedSequenceSeen = false, timedObjectiveSeen = false;
    bool timedDisallowedSequenceSeen = false;
    std::string_view roomRelative = kRoomAssetRel;
    std::string_view namedRoomVariant{};
};

// One row = one flag's whole contract: how to match it, and what it does.
// `value` is the text after `=` for a prefix flag, or empty for an exact one
// — adding a new CLI flag is exactly one new row here, not a new branch
// threaded through a growing if/else chain (open/closed: extend by adding,
// never by editing existing rows).
using ApplyFn = void (*)(ParseState&, std::string_view value);

struct FlagRule {
    std::string_view flag;
    bool             isPrefix;
    ApplyFn          apply;
};

// A scenario is deliberately only a parse-time shorthand for combinations
// already supported by AppOptions. It does not create a new runtime mode,
// configuration file, or alternate ownership path. Because flags are applied
// left-to-right, a later explicit flag can always refine the chosen scenario.
bool applyScenario(ParseState& state, std::string_view name) {
    AppOptions& o = state.o;
    if (name == "preview") {
        o.enableXR = false;
        o.basicGame = false;
        o.desktopSequence = DesktopSequenceMode::Off;
        o.mockGuardDrill = false;
        o.mockControllerDropout = false;
        o.mockHeadsetDropout = false;
        o.metaImmortal = false;
        o.wellness = false;
    } else if (name == "basic") {
        o.enableXR = false;
        o.basicGame = true;
        o.desktopSequence = DesktopSequenceMode::Off;
        o.mockGuardDrill = false;
        o.mockControllerDropout = false;
        o.mockHeadsetDropout = false;
        o.metaImmortal = false;
        o.wellness = false;
    } else if (name == "demo") {
        o.enableXR = false;
        o.basicGame = true;
        o.desktopSequence = DesktopSequenceMode::BasicDemo;
        if (o.maxFrames == 0) {
            o.maxFrames = 900;
        }
        o.mockGuardDrill = false;
        o.mockControllerDropout = false;
        o.mockHeadsetDropout = false;
        o.metaImmortal = false;
        o.wellness = false;
    } else if (name == "guard") {
        o.enableXR = false;
        o.basicGame = false;
        o.desktopSequence = DesktopSequenceMode::Off;
        o.mockGuardDrill = true;
        o.mockControllerDropout = false;
        o.mockHeadsetDropout = false;
        o.metaImmortal = false;
        o.wellness = false;
    } else if (name == "wellness") {
        o.enableXR = false;
        o.basicGame = false;
        o.desktopSequence = DesktopSequenceMode::Off;
        o.mockGuardDrill = false;
        o.mockControllerDropout = false;
        o.mockHeadsetDropout = false;
        o.metaImmortal = false;
        o.wellness = true;
    } else if (name == "campaign") {
        o.enableXR = false;
        o.basicGame = false;
        o.desktopSequence = DesktopSequenceMode::Off;
        o.mockGuardDrill = false;
        o.mockControllerDropout = false;
        o.mockHeadsetDropout = false;
        o.metaImmortal = true;
        o.wellness = false;
    } else {
        std::fprintf(stderr,
                     "[mdojoxr] ignoring unknown --scenario=%.*s "
                     "(use preview|basic|demo|guard|wellness|campaign)\n",
                     static_cast<int>(name.size()), name.data());
        return false;
    }
    std::printf("[mdojoxr] scenario preset applied: %.*s\n",
                static_cast<int>(name.size()), name.data());
    return true;
}

constexpr FlagRule kFlagRules[] = {
    {"--help", false, [](ParseState& s, std::string_view) { s.o.showHelp = true; }},
    {"-h", false, [](ParseState& s, std::string_view) { s.o.showHelp = true; }},
    {"--max-frames=", true,
     [](ParseState& s, std::string_view v) { s.timedFixedControlSeen=true;parseNonNegativeInt(v, s.o.maxFrames, "--max-frames"); }},
    {"--test-duration-seconds=", true,
     [](ParseState& s, std::string_view v) {s.timedDurationSeen=true;s.o.testDurationSeconds=parseTimedTestSeconds(v);}},
    {"--test-capture-after-seconds=", true,
     [](ParseState& s, std::string_view v) {s.timedCaptureSeen=true;s.o.testCaptureAfterSeconds=parseTimedTestSeconds(v);}},
    {"--test-window=", true,
     [](ParseState& s, std::string_view v) {
         if (v == "quiet") s.o.testWindowMode = DesktopTestWindowMode::Quiet;
         else if (v == "visible") s.o.testWindowMode = DesktopTestWindowMode::Visible;
         else if (v == "playable") s.o.testWindowMode = DesktopTestWindowMode::Playable;
         else throw std::invalid_argument("--test-window requires quiet, visible or playable");
     }},
    {"--test-view=", true,
     [](ParseState& s, std::string_view v) {
         s.testViewSeen = true;
         if (v == "front") s.o.testView = DesktopInspectionView::Front;
         else if (v == "oblique-left") s.o.testView = DesktopInspectionView::ObliqueLeft;
         else if (v == "oblique-right") s.o.testView = DesktopInspectionView::ObliqueRight;
         else if (v == "near") s.o.testView = DesktopInspectionView::Near;
         else if (v == "birdseye") s.o.testView = DesktopInspectionView::Birdseye;
         else throw std::invalid_argument("--test-view requires front, oblique-left, oblique-right, near or birdseye");
     }},
    {"--session-seconds=", true,
     [](ParseState& s, std::string_view v) {
         s.timedFixedControlSeen=true;
         parseNonNegativeInt(v, s.o.sessionSeconds, "--session-seconds");
     }},
    {"--basic-score-goal=", true,
     [](ParseState& s, std::string_view v) {
         s.timedObjectiveSeen=true;
         parseNonNegativeInt(v, s.o.basicScoreGoal, "--basic-score-goal");
     }},
    {"--wellness-cycles=", true,
     [](ParseState& s, std::string_view v) {
         s.timedObjectiveSeen=true;
         parseNonNegativeInt(v, s.o.wellnessCycles, "--wellness-cycles");
     }},
    {"--scenario=", true,
     [](ParseState& s, std::string_view v) { applyScenario(s, v); }},
    {"--screenshot=", true,
     [](ParseState& s, std::string_view v) { s.timedFixedControlSeen=true;parseNonNegativeInt(v, s.o.screenshotFrame, "--screenshot"); }},
    {"--resize-smoke=", true,
     [](ParseState& s, std::string_view v) {
         s.timedFixedControlSeen=true;
         parseNonNegativeInt(v, s.o.resizeSmokeFrame, "--resize-smoke");
     }},
    {"--screenshot-path=", true,
     [](ParseState& s, std::string_view v) {
         s.o.screenshotPath = std::string(v);
         s.o.screenshotPathExplicit = true;
     }},
    {"--replay=", true,
     [](ParseState& s, std::string_view v) {
         s.timedReplaySeen=true;
         // Setting a replay source doubles as "don't also record" — see the
         // replay-exclusivity pass below for the rest of that contract.
         s.o.replayPath = std::string(v);
         s.o.recordingPolicy = RecordingPolicy::Disabled;
     }},
    {"--replay-once", false, [](ParseState& s, std::string_view) { s.timedReplaySeen=true;s.o.replayOnce = true; }},
    {"--save-reinterpretation", false,
     [](ParseState& s, std::string_view) { s.timedReplaySeen=true;s.o.saveReinterpretation = true; }},
    {"--guided-reach-calibration", false,
     [](ParseState& s, std::string_view) { s.timedXrSeen=true;s.o.guidedReachCalibration = true; }},
    {"--reach-reference-m=", true,
     [](ParseState& s, std::string_view v) {
         parsePositiveFloat(v, s.o.reachReferenceM, "--reach-reference-m");
     }},
    {"--basic-game", false, [](ParseState& s, std::string_view) { s.o.basicGame = true; }},
    {"--desktop-sequence=", true,
     [](ParseState& s, std::string_view v) {
         if(v!="off" && v!="gallery-hover")s.timedSequenceSeen=true;
         if(v!="off" && v!="gallery-hover" && v!="basic-demo")
             s.timedDisallowedSequenceSeen=true;
         DesktopSequenceMode mode = DesktopSequenceMode::Off;
         if (!parseDesktopSequenceMode(v, mode)) {
             std::fprintf(stderr,
                          "[mdojoxr] ignoring --desktop-sequence=%.*s (use off|basic-demo|benchmark|gallery-hover)\n",
                          static_cast<int>(v.size()), v.data());
             return;
         }
         s.o.desktopSequence = mode;
         if (mode != DesktopSequenceMode::Off) {
             s.o.basicGame = true;
         }
     }},
    {"--basic-research-exercise=", true, [](ParseState& s, std::string_view v) {
        if (!selectBasicResearchExercise(s.o, v)) {
            std::fprintf(stderr, "[mdojoxr] ignoring --basic-research-exercise=%.*s "
                         "(use off|deflection|melee|mixed)\n",
                         static_cast<int>(v.size()), v.data());
        }
    }},
    {"--mock-guard-drill", false,
     [](ParseState& s, std::string_view) { s.timedMockSeen=true;s.o.mockGuardDrill = true; }},
    {"--mock-controller-dropout", false,
     [](ParseState& s, std::string_view) { s.timedMockSeen=true;s.o.mockControllerDropout = true; }},
    {"--mock-headset-dropout", false,
     [](ParseState& s, std::string_view) { s.timedMockSeen=true;s.o.mockHeadsetDropout = true; }},
    {"--metaimmortal", false, [](ParseState& s, std::string_view) { s.o.metaImmortal = true; }},
    {"--wellness", false, [](ParseState& s, std::string_view) { s.o.wellness = true; }},
    {"--level=", true,
     [](ParseState& s, std::string_view v) { s.o.level = std::string(v); }},
    {"--graphics-profile=", true,
     [](ParseState& s, std::string_view v) { s.o.graphicsProfile = std::string(v); }},
    {"--graphics-detail=", true,
     [](ParseState& s, std::string_view v) { s.o.graphicsDetail = std::string(v); }},
    {"--quality=", true,
     [](ParseState& s, std::string_view v) { s.o.quality = std::string(v); }},
    {"--room01s-render=", true,
     [](ParseState& s, std::string_view v) {
         if (!parseRoom01sRenderRecipe(v, s.o.room01sRenderRecipe)) {
             throw std::invalid_argument("invalid --room01s-render (use auto|composite-fxaa|direct2|direct4)");
         }
     }},
    {"--room01s-content=", true,
     [](ParseState& s, std::string_view v) {
         if (!parseRoom01sContent(v, s.o.room01sContent)) {
             throw std::invalid_argument("invalid --room01s-content (use reference|lean)");
         }
     }},
    {"--room01s-geometry=", true,
     [](ParseState& s, std::string_view v) {
         if (!parseRoom01sGeometry(v, s.o.room01sGeometry))
             throw std::invalid_argument("invalid --room01s-geometry (use imported|shell-v1)");
     }},
    {"--room01s-dither=", true,
     [](ParseState& s, std::string_view v) {
         if (v == "on") s.o.directDitherEnabled = true;
         else if (v == "off") s.o.directDitherEnabled = false;
         else throw std::invalid_argument("invalid --room01s-dither (use on|off)");
     }},
    {"--xr-foveation=", true,
     [](ParseState& s, std::string_view v) {
         if (!parseQuestFoveationMode(v, s.o.questFoveation))
             throw std::invalid_argument("invalid --xr-foveation (use off|none|low|medium|high|dynamic)");
         s.o.questFoveationExplicit = true;
     }},
    {"--xr-refresh-hz=", true,
     [](ParseState& s, std::string_view v) {
         if (v == "0" || v == "default") {
             s.o.questDisplayRefreshHz = 0.0f;
             s.o.xrRefreshAuto = false;
         } else if (v == "auto") {
             s.o.questDisplayRefreshHz = 0.0f;
             s.o.xrRefreshAuto = true;
         } else if (v == "72") {
             s.o.questDisplayRefreshHz = 72.0f;
             s.o.xrRefreshAuto = false;
         } else if (v == "80") {
             s.o.questDisplayRefreshHz = 80.0f;
             s.o.xrRefreshAuto = false;
         } else if (v == "90") {
             s.o.questDisplayRefreshHz = 90.0f;
             s.o.xrRefreshAuto = false;
         } else if (v == "120") {
             s.o.questDisplayRefreshHz = 120.0f;
             s.o.xrRefreshAuto = false;
         } else throw std::invalid_argument("invalid --xr-refresh-hz (use 0|72|80|90|120|auto)");
     }},
    {"--ambient-probe=", true,
     [](ParseState& s, std::string_view v) {
         if (parseAmbientProbe(v, s.o.ambientProbe)) return;
         else std::fprintf(stderr, "[mdojoxr] ignoring --ambient-probe=%.*s (use zero|sky|env|room)\n",
                           static_cast<int>(v.size()), v.data());
     }},
    {"--no-glow", false, [](ParseState& s, std::string_view) { s.o.visualGlow = false; }},
    {"--reduced-melee-glow", false,
     [](ParseState& s, std::string_view) {
         s.o.meleeGlowComfort = MeleeGlowComfort::Reduced;
     }},
    {"--normal-melee-glow", false,
     [](ParseState& s, std::string_view) {
         s.o.meleeGlowComfort = MeleeGlowComfort::Normal;
     }},
    {"--saber-trail", false, [](ParseState& s, std::string_view) { s.o.visualSaberTrail = true; }},
    {"--no-saber-trail", false, [](ParseState& s, std::string_view) { s.o.visualSaberTrail = false; }},
    {"--strict-blade-contact", false, [](ParseState& s, std::string_view) { s.o.saberContactMode = SaberContactMode::BladeOnly; }},
    {"--minimal-blade-contact", false, [](ParseState& s, std::string_view) { s.o.saberContactMode = SaberContactMode::MinimalForgiveness; }},
    {"--no-led", false, [](ParseState& s, std::string_view) { s.o.visualLed = false; }},
    {"--no-stars", false, [](ParseState& s, std::string_view) { s.o.visualStars = false; }},
    {"--stars=", true,
     [](ParseState& s, std::string_view v) {
         int count = s.o.starCount;
         if (parseNonNegativeInt(v, count, "--stars")) {
             s.o.starCount = count;
             s.o.visualStars = count > 0;
         }
     }},
    {"--no-nebula", false, [](ParseState& s, std::string_view) { s.o.visualNebula = false; }},
    {"--nebula=", true,
     [](ParseState& s, std::string_view v) {
         int count = s.o.nebulaCount;
         if (parseNonNegativeInt(v, count, "--nebula")) {
             s.o.nebulaCount = count;
             s.o.visualNebula = count > 0;
         }
     }},
    {"--animated-dojo", false, [](ParseState& s, std::string_view) { s.o.animatedDojo = true; }},
    {"--procedural-room", false,
     [](ParseState& s, std::string_view) {
         s.o.proceduralRoom = true;
         s.o.forestRoom = false;
         s.o.forestAstraRoom = false;
     }},
    {"--forest-room", false,
     [](ParseState& s, std::string_view) {
         s.o.forestRoom = true;
         s.o.forestAstraRoom = false;
         s.o.proceduralRoom = false;
     }},
    {"--forest-astra", false,
     [](ParseState& s, std::string_view) {
         s.o.forestAstraRoom = true;
         s.o.forestRoom = true;
         s.o.proceduralRoom = false;
     }},
    {"--xr", false, [](ParseState& s, std::string_view) { s.timedXrSeen=true;s.o.enableXR = true; }},
    {"--no-xr", false, [](ParseState& s, std::string_view) { s.o.enableXR = false; }},
    {"--recording=", true,
     [](ParseState& s, std::string_view v) { parseRecordingPolicy(v, s.o.recordingPolicy); }},
    {"--record", false,
     [](ParseState& s, std::string_view) { s.o.recordingPolicy = RecordingPolicy::BestEffort; }},
    {"--no-record", false,
     [](ParseState& s, std::string_view) { s.o.recordingPolicy = RecordingPolicy::Disabled; }},
    {"--mute", false, [](ParseState& s, std::string_view) { s.o.mute = true; }},
    {"--no-audio", false, [](ParseState& s, std::string_view) { s.o.mute = true; }},
    {"--gfx-profile=", true,
     [](ParseState& s, std::string_view v) {
         if (!parseGfxProfileMode(v, s.o.gfxProfile)) {
             std::fprintf(stderr, "[mdojoxr] ignoring invalid --gfx-profile (use room01|off)\n");
         }
     }},
    {"--gfx-profile-report=", true,
     [](ParseState& s, std::string_view v) { s.o.gfxProfileReportPath = std::string(v); }},
    {"--scene-scale=", true,
     [](ParseState& s, std::string_view v) {
         if (v == "native") s.o.sceneRenderScale = 1.0f;
         else if (v == "0.75") s.o.sceneRenderScale = 0.75f;
         else if (v == "0.5") s.o.sceneRenderScale = 0.5f;
         else std::fprintf(stderr, "[mdojoxr] ignoring invalid --scene-scale (use native|0.75|0.5)\n");
     }},
    {"--scene-theme=", true,
     [](ParseState& s, std::string_view v) {
         if (!parseSceneTheme(v, s.o.sceneTheme)) {
             std::fprintf(stderr, "[mdojoxr] ignoring invalid --scene-theme (use off|solarpunk|winter)\n");
         }
     }},
    {"--no-vsync", false, [](ParseState& s, std::string_view) { s.o.noVsync = true; }},
    {"--preflight-assets", false,
     [](ParseState& s, std::string_view) { s.o.preflightCommand = PreflightCommand::Assets; }},
    {"--preflight-ambient-probe", false,
     [](ParseState& s, std::string_view) {
         s.o.preflightCommand = PreflightCommand::AmbientProbe;
     }},
    {"--preflight-ambient-report=", true,
     [](ParseState& s, std::string_view v) {
         if (v.empty()) {
             std::fprintf(stderr, "[mdojoxr] ignoring empty --preflight-ambient-report path\n");
             return;
         }
         s.o.ambientProbePreflightReportPath = std::string(v);
         s.o.preflightCommand = PreflightCommand::AmbientProbe;
     }},
    {"--preflight-report=", true,
     [](ParseState& s, std::string_view v) {
         if (v.empty()) {
             std::fprintf(stderr, "[mdojoxr] ignoring empty --preflight-report path\n");
             return;
         }
         s.o.preflightReportPath = std::string(v);
         s.o.preflightCommand = PreflightCommand::Assets;
     }},
    {"--session-dir=", true,
     [](ParseState& s, std::string_view v) { s.o.sessionDir = std::string(v); }},
    {"--asset-dir=", true,
     [](ParseState& s, std::string_view v) { s.o.assetDir = std::string(v); }},
    {"--world-bundle", false,
     [](ParseState&, std::string_view) { throw std::invalid_argument("--world-bundle requires =DIR"); }},
    {"--world-bundle-sha256", false,
     [](ParseState&, std::string_view) { throw std::invalid_argument("--world-bundle-sha256 requires =SHA256"); }},
    {"--world-bundle=", true,
     [](ParseState& s, std::string_view v) {
         if (s.bundleSeen || v.empty()) throw std::invalid_argument("--world-bundle requires one nonempty value");
         s.bundleSeen = true; s.bundlePath = v;
     }},
    {"--world-bundle-sha256=", true,
     [](ParseState& s, std::string_view v) {
         if (s.bundleShaSeen || v.empty()) throw std::invalid_argument("--world-bundle-sha256 requires one nonempty value");
         s.bundleShaSeen = true; s.bundleSha = v;
     }},
    
    {"--room=", true,
     [](ParseState& s, std::string_view v) {
         ++s.roomArgumentCount;
         // Exclusive fixed-policy rooms pin a complete rendering envelope;
         // mixing room selectors would leave settings on a later room or silently discard earlier ones.
         const bool exclusiveRoom = isExclusiveSingleRoomOption(v);
         if ((s.roomOptionSeen && exclusiveRoom) || s.room03xSelected)
             throw std::invalid_argument("Fixed-policy room requires exactly one --room selection");
         s.roomOptionSeen = true;
         s.room03xSelected = exclusiveRoom;
         if (const ProceduralRoomRoute* route = findProceduralRoomRoute(v)) {
             s.namedRoomVariant = {};
             route->applySelection(s.o, v);
             s.roomExplicit = true;
             return;
         }
         s.namedRoomVariant = isNamedRoom01sVariant(v) || procedural::isNamedRoomL0201(v) ? v : std::string_view{};
         if (procedural::isNamedRoomL0201(v)) {
             s.o.roomAsset = v == "room02s2" ? procedural::kRoom02s2Uri : procedural::kRoomL0201Uri;
             s.o.proceduralRoom = s.o.forestRoom = s.o.forestAstraRoom = false;
             s.roomExplicit = true;
             return;
         }
         if (v == "room01" || v == "room01s" || isNamedRoom01sVariant(v)) {
             s.roomRelative = v != "room01"
                 ? "gltf/room01s-complete.glb" : kRoomAssetRel;
             s.roomExplicit = false; // Resolve against the final --asset-dir.
             s.o.proceduralRoom = s.o.forestRoom = s.o.forestAstraRoom = false;
             return;
         }
         s.o.roomAsset = std::string(v);
         s.roomExplicit = true;
     }},
    {"--saber=", true,
     [](ParseState& s, std::string_view v) {
         s.o.saberAsset = std::string(v);
         s.saberExplicit = true;
     }},
};

// Match one arg against the table; returns true and applies the rule on a
// hit, leaving `state` untouched on a miss so the caller can fall back to
// the "ignoring unknown arg" warning exactly as before.
bool applyFlag(std::string_view arg, ParseState& state) {
    for (const FlagRule& rule : kFlagRules) {
        if (rule.isPrefix ? startsWith(arg, rule.flag) : arg == rule.flag) {
            rule.apply(state, rule.isPrefix ? arg.substr(rule.flag.size()) : std::string_view{});
            return true;
        }
    }
    return false;
}

}  // namespace

AppOptions parseOptions(int argc, char** argv) {
    AppOptions o;
    ParseState state{o};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if(arg=="--test-duration-seconds" || arg=="--test-capture-after-seconds" || arg=="--test-view")
            throw std::invalid_argument("timed desktop test options require =value");
        if (!applyFlag(argv[i], state)) {
            std::fprintf(stderr, "[mdojoxr] ignoring unknown arg: %s\n", argv[i]);
        }
    }
    applyRoom01sVariant(o, state.namedRoomVariant);
    applyRoomL0201Variant(o, state.namedRoomVariant);
    validateProceduralRoomSelections(o);
    // Check each explicit policy request, including flags preceding --room.
    // Selection establishes defaults but must never silently erase a conflict.
    if (isRoom03s2(o.roomAsset)) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            const bool policy = arg.starts_with("--graphics-profile=") || arg.starts_with("--graphics-detail=") ||
                arg.starts_with("--quality=") || arg.starts_with("--room01s-render=") ||
                arg.starts_with("--room01s-content=") || arg.starts_with("--room01s-geometry=") ||
                arg.starts_with("--room01s-dither=") || arg.starts_with("--xr-foveation=") ||
                arg.starts_with("--scene-scale=") || arg.starts_with("--scene-theme=") ||
                arg.starts_with("--stars=") || arg.starts_with("--nebula=") ||
                arg == "--no-glow" || arg == "--animated-dojo" ||
                arg == "--procedural-room" || arg == "--forest-room" || arg == "--forest-astra";
            if (!policy) continue;
            const bool allowed = arg == "--graphics-profile=mobile" || arg == "--graphics-detail=high" ||
                arg == "--quality=mobile" || arg == "--room01s-render=direct4" ||
                arg == "--room01s-content=reference" || arg == "--room01s-geometry=imported" ||
                arg == "--room01s-dither=on" || arg == "--xr-foveation=off" ||
                arg == "--scene-scale=native" || arg == "--scene-theme=off";
            if (arg.starts_with("--stars=") || arg.starts_with("--nebula=")) {
                const auto value = arg.substr(arg.starts_with("--stars=") ? 8 : 9);
                int count = -1;
                const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), count);
                if (error != std::errc{} || end != value.data() + value.size() || count != 0)
                    throw std::invalid_argument("Room03s2 requires zero stars and nebulae");
                continue;
            }
            if (!allowed) throw std::invalid_argument("Room03s2 rejects conflicting scene policy");
        }
    }
    // Validate every explicit policy flag against the fixed Room03x2 policy,
    // including flags that appeared before --room and would otherwise be reset.
    if (isRoom03x2(o.roomAsset)) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            const bool policy = arg.starts_with("--graphics-profile=") || arg.starts_with("--graphics-detail=") || arg.starts_with("--quality=") ||
                arg.starts_with("--room01s-render=") || arg.starts_with("--room01s-content=") ||
                arg.starts_with("--room01s-geometry=") || arg.starts_with("--room01s-dither=") ||
                arg.starts_with("--xr-foveation=") || arg.starts_with("--scene-scale=") ||
                arg.starts_with("--scene-theme=") || arg == "--no-glow" || arg.starts_with("--stars=") ||
                arg == "--animated-dojo" || arg == "--procedural-room" || arg == "--forest-room" || arg == "--forest-astra";
            if (!policy) continue;
            if ((arg.starts_with("--scene-scale=") && arg != "--scene-scale=native") ||
                (arg.starts_with("--scene-theme=") && arg != "--scene-theme=off") ||
                (arg.starts_with("--quality=") && arg != "--quality=mobile") ||
                (arg.starts_with("--stars=") && arg != "--stars=0"))
                throw std::invalid_argument("Room03x2 rejects conflicting scene policy");
            AppOptions check = o;
            ParseState checkState{check};
            (void)applyFlag(arg, checkState);
            validateRoom03x2Selection(check);
        }
    }
    // Validate every explicit policy flag against the fixed Room04a1 policy,
    // including flags that appeared before --room and would otherwise be reset.
    if (isRoom04a1(o.roomAsset)) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            const bool policy = arg.starts_with("--graphics-profile=") || arg.starts_with("--graphics-detail=") || arg.starts_with("--quality=") ||
                arg.starts_with("--room01s-render=") || arg.starts_with("--room01s-content=") ||
                arg.starts_with("--room01s-geometry=") || arg.starts_with("--room01s-dither=") ||
                arg.starts_with("--xr-foveation=") || arg.starts_with("--scene-scale=") ||
                arg.starts_with("--scene-theme=") || arg == "--no-glow" || arg.starts_with("--stars=") ||
                arg.starts_with("--nebula=") || arg == "--animated-dojo" || arg == "--procedural-room" || arg == "--forest-room" || arg == "--forest-astra";
            if (!policy) continue;
            if ((arg.starts_with("--scene-scale=") && arg != "--scene-scale=native") ||
                (arg.starts_with("--scene-theme=") && arg != "--scene-theme=off") ||
                (arg.starts_with("--quality=") && arg != "--quality=mobile") ||
                (arg.starts_with("--stars=") && arg != "--stars=0") ||
                (arg.starts_with("--nebula=") && arg != "--nebula=0"))
                throw std::invalid_argument("Room04a1 rejects conflicting scene policy");
            AppOptions check = o;
            ParseState checkState{check};
            (void)applyFlag(arg, checkState);
            validateRoom04a1Selection(check);
        }
    }
    // Reapply each explicit policy flag to a fixed-policy copy, including
    // flags before --room which the selection otherwise overwrites.
    if (isRoom04x1(o.roomAsset)) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            const bool policy = arg.starts_with("--graphics-profile=") || arg.starts_with("--graphics-detail=") || arg.starts_with("--quality=") ||
                arg.starts_with("--room01s-render=") || arg.starts_with("--room01s-content=") ||
                arg.starts_with("--room01s-geometry=") || arg.starts_with("--room01s-dither=") ||
                arg.starts_with("--xr-foveation=") || arg.starts_with("--scene-scale=") ||
                arg.starts_with("--scene-theme=") || arg == "--no-glow" || arg == "--no-led" ||
                arg == "--no-stars" || arg.starts_with("--stars=") || arg == "--no-nebula" ||
                arg.starts_with("--nebula=") || arg == "--animated-dojo" ||
                arg == "--procedural-room" || arg == "--forest-room" || arg == "--forest-astra";
            if (!policy) continue;
            if ((arg.starts_with("--scene-scale=") && arg != "--scene-scale=native") ||
                (arg.starts_with("--scene-theme=") && arg != "--scene-theme=off") ||
                (arg.starts_with("--quality=") && arg != "--quality=mobile"))
                throw std::invalid_argument("Room04x1 rejects conflicting scene policy");
            if (arg.starts_with("--stars=") || arg.starts_with("--nebula=")) {
                const bool stars = arg.starts_with("--stars=");
                const auto value = arg.substr(stars ? 8 : 9);
                int count = 0;
                const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), count);
                if (error != std::errc{} || end != value.data() + value.size() ||
                    count != (stars ? kRoom04x1StarCount : 0))
                    throw std::invalid_argument("Room04x1 requires its fixed star and nebula counts");
            }
            AppOptions check = o;
            ParseState checkState{check};
            (void)applyFlag(arg, checkState);
            validateRoom04x1Selection(check);
        }
    }
    if (!state.roomExplicit) o.roomAsset = joinAssetPath(o.assetDir, state.roomRelative);
    if (!state.saberExplicit) o.saberAsset = joinAssetPath(o.assetDir, kSaberAssetRel);
    if (state.bundleSeen || state.bundleShaSeen) {
        if (!state.bundleSeen || !state.bundleShaSeen)
            throw std::invalid_argument("--world-bundle and --world-bundle-sha256 must be supplied together");
        throw std::invalid_argument("world bundles are unavailable in this product configuration");
    }
    if (state.testViewSeen && (!state.timedDurationSeen || !state.timedCaptureSeen))
        throw std::invalid_argument("--test-view requires the paired timed desktop Basic capture protocol");
#if defined(ANDROID) || defined(__ANDROID__)
    if (state.testViewSeen)
        throw std::invalid_argument("--test-view is desktop inspection only");
#endif
    if(state.timedDurationSeen || state.timedCaptureSeen) {
        if(!state.timedDurationSeen || !state.timedCaptureSeen ||
           o.testCaptureAfterSeconds>=o.testDurationSeconds)
            throw std::invalid_argument("timed desktop test requires paired seconds with capture before duration");
        if(!o.screenshotPathExplicit || o.screenshotPath.empty())
            throw std::invalid_argument("timed desktop test requires a nonempty explicit screenshot path");
        // Explicit L02 playable demos use the same native wall clock and recorder.
        // Keep quiet capture, benchmark and conflicting termination routes separate.
        const bool timedPlayableDemo = o.testWindowMode == DesktopTestWindowMode::Playable &&
            o.desktopSequence == DesktopSequenceMode::BasicDemo &&
            o.recordingPolicy == RecordingPolicy::Required && o.sessionDir != "sessions" &&
            !state.testViewSeen && !state.timedDisallowedSequenceSeen;
        if(state.timedFixedControlSeen || state.timedXrSeen || state.timedReplaySeen ||
           state.timedMockSeen || (state.timedSequenceSeen && !timedPlayableDemo) || state.timedObjectiveSeen ||
           o.maxFrames!=0 || o.sessionSeconds!=0 || o.screenshotFrame!=0 || o.resizeSmokeFrame!=0 ||
           o.enableXR || !o.replayPath.empty() || o.replayOnce || o.saveReinterpretation ||
           !o.basicGame || (o.desktopSequence!=DesktopSequenceMode::Off &&
                            o.desktopSequence!=DesktopSequenceMode::GalleryHover && !timedPlayableDemo) || o.metaImmortal || o.wellness ||
           o.mockGuardDrill || o.mockControllerDropout || o.mockHeadsetDropout || o.guidedReachCalibration ||
           o.basicScoreGoal!=0 || o.wellnessCycles!=0 || o.basicResearchPolicy!=BasicResearchPolicy::Disabled ||
           o.basicTraining.exercise!=BasicExercise::Deflection || o.questAutomatedTest ||
           o.preflightCommand!=PreflightCommand::None)
            throw std::invalid_argument("timed desktop test requires unbounded Basic desktop gameplay with no XR, replay, incompatible scripted input or competing capture/termination");
    }
    if (o.desktopSequence == DesktopSequenceMode::Benchmark) {
        if (o.enableXR || !o.replayPath.empty() || o.metaImmortal || o.wellness ||
            !o.basicGame || o.questAutomatedTest || o.sessionDir == "sessions") {
            throw std::invalid_argument("desktop benchmark requires Basic desktop input, no XR/replay/alternate mode, and an isolated --session-dir");
        }
        o.recordingPolicy = RecordingPolicy::Disabled;
    }
    if (!o.replayPath.empty()) {
        // Replay is a read-only, source-exclusive mode: recorded frames are
        // already recorder truth, so do not mix them with live/desktop input
        // or create a second recording unless a later explicit feature adds it.
        o.enableXR = false;
        o.basicGame = false;
        o.desktopSequence = DesktopSequenceMode::Off;
        o.mockGuardDrill = false;
        o.mockControllerDropout = false;
        o.mockHeadsetDropout = false;
        o.guidedReachCalibration = false;
        o.recordingPolicy = RecordingPolicy::Disabled;
    }
    if (o.room01sGeometry == Room01sGeometry::ShellV1 &&
        o.preflightCommand != PreflightCommand::None) {
        throw std::invalid_argument("shell-v1 has no CPU preflight recipe; imported preflight cannot describe this geometry");
    }
#ifndef ANDROID
    resolveDesktopTestOptions(o);
#endif
    return o;
}

void resolveDesktopTestOptions(AppOptions& options) {
    if (options.showHelp || options.preflightCommand != PreflightCommand::None) return;
    // Timed previews remain silent even when their window is explicitly visible.
    if (options.testDurationSeconds > 0) options.mute = true;
    if (!quietDesktopTest(options)) return;
    if (options.enableXR)
        throw std::invalid_argument("quiet desktop testing cannot start XR; select --test-window=visible explicitly");
    options.mute = true;
    if (options.testDurationSeconds == 0 && options.maxFrames == 0 && options.sessionSeconds == 0 &&
        !(options.replayOnce && !options.replayPath.empty())) {
        const int target = std::max(options.screenshotFrame, options.resizeSmokeFrame);
        if (target > 1000000)
            throw std::invalid_argument("quiet test target exceeds the bounded frame limit");
        options.maxFrames = std::max(120, target + 8);
    }
}

void printUsage(const char* exeName) {
    const char* name = (exeName && exeName[0]) ? exeName : "mdojoxr";
    std::printf(
        
        name);
}

}  // namespace mdojo
