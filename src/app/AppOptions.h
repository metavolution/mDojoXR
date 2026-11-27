#pragma once

#include <string>
#include <memory>

#include "app/AmbientProbe.h"
#include "app/RecordingPolicy.h"
#include "app/GfxProfile.h"
#include "app/QuestEyeResolutionPolicy.h"
#include "app/QuestDiagnosticView.h"
#include "app/QuestFoveationPolicy.h"
#include "app/SceneThemeSelection.h"
#include "app/DesktopInspectionView.h"
#include "app/Room01sRenderRecipe.h"
#include "render/Room01sContent.h"
#include "render/Room01sGeometry.h"
#include "gameplay/SaberContactPolicy.h"
#include "gameplay/BasicTrainingPolicy.h"
#include "render/MeleeDroneGlow.h"
#include "tracking/DesktopDemoSequence.h"



namespace mdojo {

// Exactly one renderer-free command may own startup dispatch. Keeping this as
// one policy value instead of overlapping booleans makes CLI order explicit:
// the last preflight flag wins, like the other table-driven options.
enum class PreflightCommand {
    None,
    Assets,
    AmbientProbe,
};

enum class DesktopTestWindowMode { Automatic, Quiet, Visible, Playable };

struct AppOptions {
    bool        questAutomatedTest = false; // Explicit Android diagnostic; never live tracking.
    bool        questFrameTrace = false; // Opt-in bounded Room02s2/Room03a automation evidence.
    bool        questLiveFrameTrace = false; // Separate live OpenXR projection trace.
    std::uint32_t questRunSeconds = 0; // Android monotonic wall limit; 0 = unbounded.
    std::uint32_t questCaptureAfterSeconds = 0; // Live seven-second observation; 0 = disabled.
    QuestDiagnosticView questDiagnosticView = QuestDiagnosticView::Legacy;
    std::string questAutomationRunToken; // Bounded Android diagnostic launch identity; empty for normal play.
    int         maxFrames   = 0;        // 0 = run until window close
    int         sessionSeconds = 0;     // 0 = no source-time session limit
    int         basicScoreGoal = 0;     // 0 = Basic free-play remains open-ended
    // Deliberately opt-in research exercise; absent means original Deflection.
    BasicResearchPolicy basicResearchPolicy = BasicResearchPolicy::Disabled;
    BasicTrainingPolicy basicTraining{};
    int         wellnessCycles = 0;     // 0 = FlowGuideMode remains open-ended
    int         screenshotFrame = 0;    // >0: capture that frame to screenshotPath
    int         resizeSmokeFrame = 0;   // >0: capture-free one-shot desktop resize before this frame
    int         testDurationSeconds = 0; // paired desktop presentation wall-time test; 0 = disabled
    int         testCaptureAfterSeconds = 0; // requested time after first confirmed presentation
    DesktopInspectionView testView = DesktopInspectionView::Front; // presentation-only timed inspection
    // Optional explicit live-XR body-scale calibration. This is the measured
    // headset-origin -> lead-controller grip distance at a comfortable full
    // reach reference pose; 0 means "unknown". It is never inferred from
    // controller extrema. Synthetic sources carry their own authored scale.
    float       reachReferenceM = 0.0f;
    bool        guidedReachCalibration = false; // live-XR explicit gesture acquisition
    // Distinguish the default build-local preview artifact from an explicit
    // caller path. main.cpp preserves only explicit relative paths across its
    // shader-directory rehome step.
    bool        screenshotPathExplicit = false;
    bool        enableXR    = false;    // desktop CLI: optional tracking-only OpenXR; Quest borrows its graphics XR source
    bool        basicGame   = false;    // mouse/keyboard play instead of scripted mock
    DesktopSequenceMode desktopSequence = DesktopSequenceMode::Off; // automated Room 01 desktop interaction sequence
    bool        mockGuardDrill = false; // opt-in scripted two-hand mock profile
    bool        mockControllerDropout = false; // deterministic mock controller-loss interval
    bool        mockHeadsetDropout = false; // deterministic mock headset-loss interval
    bool        metaImmortal = false;   // run the MeTaImmOrTaL combat levels
    bool        wellness    = false;    // run the FlowGuideMode movement-wellness session
    SaberContactMode saberContactMode = SaberContactMode::MinimalForgiveness;
    RecordingPolicy recordingPolicy = RecordingPolicy::BestEffort;
    bool        mute        = false;    // disable audio (force the null sink)
    GfxProfileMode gfxProfile = GfxProfileMode::Off;
    std::uint32_t questProfileWindows = 1;
    QuestEyeResolution questEyeResolution = QuestEyeResolution::RoomDefault;
    float questEyeRenderScale = 1.0f; // Android startup only; native default, explicit diagnostic scales.
    float sceneRenderScale = 1.0f; // Independent scene scale; output and HUD stay at eye allocation.
    std::string gfxProfileReportPath; // empty: sessionDir/gfx-profile.json
    bool        noVsync     = false;    // uncapped present (profiling/capture)
    bool        showHelp    = false;
    PreflightCommand preflightCommand = PreflightCommand::None;
    std::string preflightReportPath;      // optional asset-preflight JSON report
    std::string ambientProbePreflightReportPath; // optional diagnostic-request JSON receipt
    bool        replayOnce = false;     // with replayPath, exit after the final frame
    bool        saveReinterpretation = false; // persist an isolated replay-derived review bundle
    std::string replayPath;             // read-only .mdojoxr frame source
    std::string level       = "1";      // MeTaImmOrTaL start level: 1 | 2 | survival
    // Public graphics settings. Empty means use the desktop compatibility
    // adapter below. Profile/detail are intentionally independent from output
    // resolution, present mode, and XR-vs-window presentation transport.
    std::string graphicsProfile;         // mobile | desktop
    std::string graphicsDetail;          // low | high
    std::string quality;                 // legacy renderer-tier adapter: basic|mobile|standard|high
    Room01sRenderRecipe room01sRenderRecipe = Room01sRenderRecipe::Auto;
    Room01sGeometry room01sGeometry = Room01sGeometry::Imported;
    Room01sContent room01sContent = Room01sContent::Reference;
    bool room01sPrototype3 = false; // named room01s3 renderer experiments; prior recipes stay unchanged
    bool directDitherEnabled = true; // --room01s-dither=off is an explicit direct diagnostic
    QuestFoveationMode questFoveation = QuestFoveationMode::Off; // --xr-foveation=off|none|low|medium|high|dynamic Quest FDM experiment
    bool questFoveationExplicit = false; // true when --xr-foveation or mdojoxr.xrFoveation was explicitly supplied
    float questDisplayRefreshHz = 0.0f; // --xr-refresh-hz=0|72|80|90|120|auto (0 = room policy default)
    bool xrRefreshAuto = false; // --xr-refresh-hz=auto enables adaptive 90/120 Hz + foveation escalation
    std::string pipelineCachePath{}; // Optional persistent VkPipelineCache file path.
    SceneTheme sceneTheme = SceneTheme::Off; // startup presentation palette
    AmbientProbe ambientProbe = AmbientProbe::Stable; // test-only; High desktop tier only

    // ── Procedural visual kit (render/DojoScene.h DojoVisualConfig) ──
    bool visualGlow     = true;   // --no-glow: energy-grout seam glow
    bool visualLed      = true;   // --no-led: retrofuturism LED light bars
    bool visualStars    = true;   // --no-stars / --stars=0: starfield background
    int  starCount      = 1500;   // --stars=N
    bool visualNebula   = true;   // --no-nebula / --nebula=0: nebula clouds
    int  nebulaCount    = 5;      // --nebula=N
    bool animatedDojo   = false;  // --animated-dojo: animate admitted guides, glow and LED bars
    bool visualSaberTrail = false; // --saber-trail: optional translucent motion persistence
    MeleeGlowComfort meleeGlowComfort = MeleeGlowComfort::Normal; // optional lower-emission melee spheres
    bool proceduralRoom = false;  // --procedural-room: skip the glb, build a procedural shell
    bool forestAstraRoom = false; // --forest-astra: rooted-flower clearing alternative
    bool forestRoom     = false;  // --forest-room: procedural Forest Lichtung clearing room

    std::string sessionDir  = "sessions";
    std::string screenshotPath = "preview.ppm";
    std::string assetDir    = "assets";
    std::string roomAsset   = "assets/gltf/room01-complete.glb";
    // Optional immutable source intent. Desktop main binds the trusted launch
    // root before changing the process working directory; null means cook.
    
    std::string saberAsset  = "assets/gltf/obi_wans_light_saber.glb";
    DesktopTestWindowMode testWindowMode = DesktopTestWindowMode::Automatic;
};

// Manual launches keep their interactive window. Bounded/scripted desktop
// checks default to hidden WSI; callers must explicitly opt into visibility.
[[nodiscard]] inline bool quietDesktopTest(const AppOptions& options) noexcept {
    if (options.testWindowMode != DesktopTestWindowMode::Automatic)
        return options.testWindowMode == DesktopTestWindowMode::Quiet;
    return !options.questAutomatedTest && (options.testDurationSeconds > 0 || options.maxFrames > 0 ||
        options.sessionSeconds > 0 || options.screenshotFrame > 0 ||
        (options.replayOnce && !options.replayPath.empty()) ||
        options.resizeSmokeFrame > 0 || options.desktopSequence != DesktopSequenceMode::Off ||
        options.gfxProfile != GfxProfileMode::Off);
}

// Timed captures normally isolate live controls. A human-operated tour must
// explicitly request the playable window; quiet runs never consume live input.
[[nodiscard]] inline bool desktopLiveInputEnabled(const AppOptions& options) noexcept {
    return !quietDesktopTest(options) &&
        (options.testDurationSeconds == 0 ||
         options.testWindowMode == DesktopTestWindowMode::Playable);
}

// Idempotent desktop-only normalization, before tracking/window/audio startup.
void resolveDesktopTestOptions(AppOptions& options);

AppOptions parseOptions(int argc, char** argv);
void printUsage(const char* exeName);

}  // namespace mdojo
