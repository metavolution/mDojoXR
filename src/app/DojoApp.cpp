#include "app/DojoApp.h"

#include "app/AmbientProbePolicy.h"

#include <cstdlib>
#include <exception>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "mgfx/vk/PresentModePolicy.h"

#include "app/AudioEngineConfigResolver.h"
#include "app/DesktopPresentationRecipeResolver.h"
#include "app/DesktopPresentationRuntime.h"
#include "app/DesktopQualityPolicy.h"
#include "app/DesktopRunLoop.h"
#include "app/EffectiveSessionSummary.h"
#include "app/SessionRunPreparation.h"
#include "app/TrackingPipelineConfigResolver.h"
#include "app/SessionRuntime.h"
#include "app/SessionExecution.h"
#include "app/SessionFinalization.h"
#include "app/Room03b2Selection.h"
#include "audio/AudioEngineFactory.h"
#include "gameplay/GameSystemFactory.h"
#include "gameplay/GameplayDerivationProvenance.h"
#include "movement/MovementDerivationProvenance.h"
#include "tracking/TrackingPipeline.h"
#include "training/SanctuaryFocusHarmony.h"

// DojoApp is the composition root, not the frame scheduler. Its control flow
// deliberately reads as three coarse phases:
//
//   prepare   resolve policy and construct durable owners
//   execute   SessionExecution advances durable truth; DesktopRunLoop projects it
//   finalize  SessionFinalization freezes/publishes terminal evidence
//
// This keeps subsystem ownership visible here while the mutable per-frame
// mechanics live beside their own invariants in DesktopRunLoop.

namespace mdojo {

namespace {

// Startup banners: one line per mode/feature that wants to announce itself
// when active. Table-driven for the same reason AppOptions.cpp's FlagRule
// table replaced its own if/else chain: a new mode becomes one new row here,
// not a new branch threaded through run() — which is exactly the shape that
// let `--wellness` slip in earlier without ever getting a startup banner.
// `active` decides whether to print; `message` only runs when active, so it
// can safely build a string from option fields (e.g. the campaign level).
struct StartupBanner {
    bool (*active)(const AppOptions&, GameMode);
    std::string (*message)(const AppOptions&);
};

constexpr StartupBanner kStartupBanners[] = {
    {[](const AppOptions& o, GameMode mode) {
         return mode == GameMode::Basic && o.basicScoreGoal > 0;
     },
     [](const AppOptions& o) -> std::string {
         return "basic practice drill: score " + std::to_string(o.basicScoreGoal) +
                " to complete";
     }},
    {[](const AppOptions& o, GameMode) { return o.basicGame; },
     [](const AppOptions&) -> std::string {
         return "basic game: mouse aims the saber, LMB thrusts, "
                "MMB swings, RMB guards/deflects, WASD moves, "
                "Q/E fly down/up, ESC quits";
     }},
    // Gated on the run's one resolved mode, never raw flags, so a conflict
    // cannot produce banners for a policy that lost precedence.
    {[](const AppOptions&, GameMode mode) { return mode == GameMode::MetaImmortal; },
     [](const AppOptions& o) -> std::string {
         return "MeTaImmOrTaL campaign (start level '" + o.level +
                "'): deflect, intercept, survive";
     }},
    {[](const AppOptions&, GameMode mode) { return mode == GameMode::Wellness; },
     [](const AppOptions& o) -> std::string {
         std::string message = "wellness flow: guide the blade through each station in "
                               "turn — no combat, no failure state";
         if (o.wellnessCycles > 0) {
             message += "; curriculum goal: " + std::to_string(o.wellnessCycles) +
                        " complete breath-and-hold cycles";
         }
         return message;
     }},
};

void printStartupBanners(const AppOptions& options, const CareerProfile& career,
                         const FocusPlan& focusPlan, bool replayRun, GameMode mode) {
    for (const StartupBanner& banner : kStartupBanners) {
        if (banner.active(options, mode)) {
            std::printf("[mdojoxr] %s\n", banner.message(options).c_str());
        }
    }

    // Career greeting: progression persists across runs (career.json, written
    // at exit by SessionOutcome). Reading it here opens each session by
    // reminding the player where they left off and which movement dimension to
    // train next — the cross-session read-side of the vision's feedback loop,
    // closing what the exit-time career-best lines started. loadCareerProfile
    // is fault-tolerant: a first-ever run (or an absent/corrupt file) yields a
    // zero-session profile and this stays silent, so there is nothing to carry.
    if (career.sessionsPlayed > 0) {
        const bool currentFocus = focusPlan.hasConfirmedFocus;
        const bool recalibrating = focusPlan.state == FocusPlanState::Recalibrate;
        if (replayRun) {
            if (currentFocus) {
                std::printf("[mdojoxr] career: review only — %u completed sessions, "
                            "best grade %u/5 stars, prior focus: %s\n",
                            career.sessionsPlayed, career.bestSessionStars,
                            sessionFocusLabel(static_cast<SessionGrade::Focus>(career.lastFocus)));
            } else if (recalibrating) {
                std::printf("[mdojoxr] career: review only — %u completed sessions, "
                            "stored movement progression uses derivation revision %u; "
                            "current revision is %u\n",
                            career.sessionsPlayed, career.movementDerivationRevision,
                            kMovementDerivationRevision);
            } else {
                std::printf("[mdojoxr] career: review only — %u completed sessions, "
                            "best grade %u/5 stars, no movement focus established yet\n",
                            career.sessionsPlayed, career.bestSessionStars);
            }
        } else {
            if (currentFocus) {
                std::printf(
                    "[mdojoxr] career: entering session #%u — best grade %u/5 stars, "
                    "carry-over focus: %s (intensity %.0f%%)\n",
                    focusPlan.sessionNumber, career.bestSessionStars,
                    sessionFocusLabel(static_cast<SessionGrade::Focus>(career.lastFocus)),
                    static_cast<double>(focusPlan.strength01 * 100.0f));
            } else if (recalibrating) {
                std::printf(
                    "[mdojoxr] career: entering session #%u — movement analytics revision "
                    "%u -> %u; stale focus/bests quarantined until fresh evidence\n",
                    focusPlan.sessionNumber, career.movementDerivationRevision,
                    kMovementDerivationRevision);
            } else {
                std::printf(
                    "[mdojoxr] career: entering session #%u — best grade %u/5 stars, "
                    "movement focus awaiting sufficient evidence\n",
                    focusPlan.sessionNumber, career.bestSessionStars);
            }
        }
    }

    // Turn that confirmed carried training thread into the session's directive
    // (training/TrainingFocus.h). Purely derived from the career profile and
    // printed as an opening cue; the plan's emphasis knobs are the extension
    // point a mode can later scale its adaptive mechanic by. Always printed —
    // a first-ever run opens on the warm-up plan instead of staying silent.
    std::printf("[mdojoxr] %s%s — %s\n", replayRun ? "REVIEW: " : "", focusPlan.title,
                focusPlan.directive.c_str());

    if (isProcedural2B2RoomUri(options.roomAsset)) {
        if (const auto baseRecipe = room03b2::parse(options.roomAsset)) {
            const auto harmonized = harmonizeSanctuaryRecipe(*baseRecipe, focusPlan);
            char harmonyLine[kSanctuaryHarmonySummaryCap] = {};
            if (formatSanctuaryHarmonySummary(
                    focusPlan, harmonized, harmonyLine, sizeof(harmonyLine))) {
                std::printf("%s\n", harmonyLine);
            }
        }
    }
}

// The HUD needs a TTF for the text pass. Prefer a project override, then
// the Debian system fonts mGFX's own demos rely on. Returns nullptr (HUD
// disabled) when nothing is found — the game must still run without it.
const char* resolveHudFont() {
    static const char* candidates[] = {
        "assets/fonts/hud.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    };
    for (const char* path : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) return path;
    }
    return nullptr;
}

EffectiveSessionMode effectiveSessionMode(GameMode mode) {
    switch (mode) {
        case GameMode::Basic: return EffectiveSessionMode::Basic;
        case GameMode::MetaImmortal: return EffectiveSessionMode::MetaImmortal;
        case GameMode::Wellness: return EffectiveSessionMode::Wellness;
    }
    return EffectiveSessionMode::Basic;
}

}  // namespace

DojoApp::DojoApp(AppOptions options) : m_options(std::move(options)) {
    resolveDesktopTestOptions(m_options);
}

int DojoApp::run() {
    using namespace mgfx;

    // ── Tracking ingress first ────────────────────────────────────────────
    // Replay files are persisted recorder truth. Validate/select that source
    // before creating any window, Vulkan resource, or scene asset: a corrupt
    // or semantically invalid recording is an input failure, not a renderer
    // failure. This keeps the authoritative flow explicit and lets replay
    // rejection fail fast on machines where desktop presentation is unavailable.
    TrackingPipeline trackingPipeline(resolveTrackingPipelineConfig(m_options));
    const SessionRunPreparation prepared =
        prepareSessionRun(m_options, trackingPipeline);
    if (prepared.failure ==
        SessionRunPreparationFailure::RequestedReplayUnavailable) {
        const char* detail = trackingPipeline.replayLoadError();
        std::fprintf(stderr,
                     "[mdojoxr] replay failed, aborting before desktop preview startup: %s\n",
                     detail != nullptr ? detail : "unspecified load failure");
        return 1;
    }
    if (prepared.recording.attempted && !prepared.recording.started) {
        std::fprintf(stderr, "[mdojoxr] recording %s%s\n",
                     TrackingPipeline::recordingStartStatusName(prepared.recording.status),
                     prepared.recording.blocksRun
                         ? " — required capture aborting before desktop preview"
                         : " — continuing without session file");
    }
    if (!prepared.ready()) return 1;

    const CareerProfile& career = prepared.career;
    const SessionEvidencePlan& evidencePlan = prepared.evidence;
    const SessionRunPlan& sessionPlan = prepared.plan;

    // ── Prepare: desktop presentation and session composition ───────────────
    // Startup follows a separate failure rule from an active session. A
    // recorder may already own raw bytes, but no completed domain step exists
    // yet, so a presentation-startup failure must retire capture and report a
    // diagnostic without inventing outcome sidecars or career progression.
    bool sessionPrepared = false;
    try {
    // Resolve once, then reuse this app-owned value for engine setup, the
    // startup line, and durable context. This prevents diagnostics/review from
    // drifting from the tier mGFX is actually asked to use.
    const DesktopQualityResolution quality = resolveDesktopQuality(m_options);
    const AmbientProbe activeMeshAmbientProbe =
        resolveAmbientProbe(m_options.ambientProbe, quality.graphics);
    if (quality.explicitRequest) {
        if (quality.invalid) {
            std::fprintf(stderr,
                         "[mdojoxr] invalid graphics selection "
                         "(profile=%s detail=%s legacy-quality=%s); "
                         "using %.*s/%.*s\n",
                         m_options.graphicsProfile.empty() ? "<inherit>" : m_options.graphicsProfile.c_str(),
                         m_options.graphicsDetail.empty() ? "<inherit>" : m_options.graphicsDetail.c_str(),
                         m_options.quality.empty() ? "<default>" : m_options.quality.c_str(),
                         static_cast<int>(quality.graphics.profileName().size()),
                         quality.graphics.profileName().data(),
                         static_cast<int>(quality.graphics.detailName().size()),
                         quality.graphics.detailName().data());
        } else {
        if (quality.downgraded) {
            std::fprintf(stderr,
                         "[mdojoxr] --quality=%s is unavailable during desktop preview; "
                         "using %s\n",
                         quality.requested.data(), quality.effective.data());
        }
        }
    }
    if (m_options.ambientProbe != AmbientProbe::Stable) {
        if (activeMeshAmbientProbe != AmbientProbe::Stable) {
            std::printf("[mdojoxr] ambient diagnostic probe: %s\n",
                        ambientProbeName(activeMeshAmbientProbe));
        } else {
            std::fprintf(stderr,
                         "[mdojoxr] --ambient-probe requires --quality=high; keeping stable mesh path\n");
        }
    }

    // HUD text overlay: enabled only when a font is available.
    const char* hudFont = resolveHudFont();
    // Keep an explicit diagnostic escape hatch: the HUD is optional, and
    // being able to remove it without changing scene composition makes it
    // possible to distinguish overlay faults from scene/post-process faults.
    const bool hudEnabled = hudFont != nullptr && std::getenv("MDOJOXR_NO_HUD") == nullptr;
    if (!hudEnabled) {
        std::fprintf(stderr, "[mdojoxr] no HUD font found — running without HUD\n");
    }
    const DesktopPresentationRecipe desktopRecipe = resolveDesktopPresentationRecipe(
        m_options, quality, activeMeshAmbientProbe, hudFont, hudEnabled);
    // The native window is durable host state, not device state. It is created
    // before the island and therefore outlives every future GPU generation.
    vk::Window hostWindow(vk::Window::CreateInfo{
        .width = desktopRecipe.width,
        .height = desktopRecipe.height,
        .title = desktopRecipe.title.c_str(),
        // Follow the live desktop's coordinate extent, including X11 scaling.
        // Exclusive video-mode dimensions can exceed that visible area and
        // clip the right/bottom of the view instead of centering the scene.
        .fullscreenWindowed = !quietDesktopTest(m_options),
        .visible = !quietDesktopTest(m_options),
    });
    std::printf("[mdojoxr] test window: %s; audio=%s; desktop-input=%s\n",
                quietDesktopTest(m_options) ? "hidden-wsi" : "visible-wsi",
                m_options.mute ? "muted" : "enabled",
                desktopLiveInputEnabled(m_options) ? "enabled" : "disabled");
    // The complete device-owned closure now has one explicit app owner.
    // These aliases are scoped to this generation and never enter durable
    // tracking, gameplay, recorder, or finalization state.
    auto desktop = std::make_unique<DesktopPresentationRuntime>(hostWindow, desktopRecipe);

    const std::string_view presentMode = vk::presentModeName(desktop->swapchain().presentMode());
    std::printf("[mdojoxr] desktop present mode: %.*s%s\n",
                static_cast<int>(presentMode.size()), presentMode.data(),
                m_options.noVsync ? " (uncapped requested)" : "");
    std::printf("[mdojoxr] presentation retirement: %s\n",
                desktop->swapchain().presentationRetirementModeName());
    if (!desktop->swapchain().usesExplicitPresentRetirement()) {
        std::fprintf(stderr,
                     "[mdojoxr] warning: swapchain maintenance1 unavailable; "
                     "using device-idle presentation retirement fallback\n");
    }

    // Capture the startup asset decision for the operator summary. The active
    // runner refreshes this copied provenance if a device reconstruction loads
    // a different fallback/adoption outcome.
    DojoSceneAssetStatus sceneAssetStatus = desktop->sceneAssetStatus();

    // One post-resolution operator line makes a desktop research run
    // reproducible without turning startup policy into recorder, gameplay, or
    // persistence data. A live-XR primary explicitly carries its real fallback
    // because sampling can fail later without changing source ownership.
    char effectiveSession[256] = {};
    const EffectiveRecordingState recordingState = !recordingEnabled(m_options.recordingPolicy)
        ? EffectiveRecordingState::Disabled
        : (trackingPipeline.recording() ? EffectiveRecordingState::Active
                                        : EffectiveRecordingState::Unavailable);
    const EffectiveSessionSummaryInput effectiveSessionInput{
        .source = trackingStartupSourceName(trackingPipeline.startupSource()),
        .mode = effectiveSessionMode(sessionPlan.mode),
        .recording = recordingState,
        .recordingPolicy = m_options.recordingPolicy,
        .sessionSeconds = m_options.sessionSeconds,
        .objective = sessionPlan.objective.contextName(),
        .objectiveGoal = sessionPlan.objective.goal,
        .level = m_options.level.c_str(),
        .requestedDesktopQuality = quality.requested.data(),
        .effectiveDesktopQuality = quality.effective.data(),
        .roomAsset = dojoRoomAssetStateName(sceneAssetStatus.room),
        .saberAsset = dojoSaberAssetStateName(sceneAssetStatus.saber),
    };
    if (formatEffectiveSessionSummary(effectiveSessionInput, effectiveSession,
                                      sizeof(effectiveSession))) {
        std::printf("%s\n", effectiveSession);
    }

    printStartupBanners(m_options, career, sessionPlan.focusPlan,
                        sessionPlan.replayRun, sessionPlan.mode);
    if (sessionPlan.replayRun) {
        std::printf(
            "[mdojoxr] replaying %zu verified frames%s from %s — rawSession=%llu "
            "trackingLayout=v%u/%uB; interpretation=%s; gameplay=%s; movement=%s; "
            "historical gameplay reproduction NOT claimed\n",
            trackingPipeline.replayFrameCount(),
            m_options.replayOnce ? " once" : "",
            m_options.replayPath.c_str(),
            static_cast<unsigned long long>(sessionPlan.replayIdentity.sessionId),
            sessionPlan.replayIdentity.trackingFormatVersion,
            sessionPlan.replayIdentity.persistedFrameSize,
            sessionInterpretationKindName(sessionPlan.interpretationKind),
            kGameplayDerivationRevisionName,
            kMovementDerivationRevisionName);
    }

    // The active domain receives an already-resolved construction spec. Raw
    // CLI syntax and persisted career policy cannot leak into the frame loop or
    // concrete gameplay factory after this point.
    SessionRuntime sessionRuntime(makeGameSystem(sessionPlan.gameSystem));
    SessionExecution sessionExecution(trackingPipeline, sessionRuntime);

    // Audio tells (§3.2): the arena emits spatialised combat cues each frame; a
    // backend-agnostic engine (miniaudio on Debian, null when muted/headless)
    // renders them. Gameplay remains audio-unaware; DesktopRunLoop only projects
    // completed-step cue facts into this sink.
    std::unique_ptr<audio::AudioEngine> sound =
        audio::makeAudioEngine(resolveAudioEngineConfig(m_options));
    std::printf("[mdojoxr] audio backend: %s\n", sound->backendName());
    // The active desktop phase owns transient per-step state and the ordering
    // transaction, while every durable owner remains visibly composed here.
    // This keeps DojoApp focused on prepare -> execute -> finalize rather than
    // becoming the mutable frame-state machine itself.
    DesktopRunLoop runLoop(
        DesktopRunLoopConfig{
            .termination = sessionPlan.termination,
            .objective = sessionPlan.objective,
            .focusPlan = sessionPlan.focusPlan,
            .screenshotPath = evidencePlan.screenshot.path,
            .screenshotFrame = evidencePlan.screenshot.targetFrame,
            .testDurationSeconds = m_options.testDurationSeconds,
            .testCaptureAfterSeconds = m_options.testCaptureAfterSeconds,
            .testView = m_options.testView,
            .resizeSmokeFrame = m_options.resizeSmokeFrame,
            .ambientProbe = activeMeshAmbientProbe,
            .basicGame = m_options.basicGame,
            .desktopSequence = m_options.desktopSequence,
            .hudEnabled = hudEnabled,
            .replayRun = sessionPlan.replayRun,
            .gfxProfile = m_options.gfxProfile,
            .gfxProfileReportPath = m_options.gfxProfileReportPath.empty()
                ? m_options.sessionDir + "/gfx-profile.json" : m_options.gfxProfileReportPath,
            .desktopInputEnabled = desktopLiveInputEnabled(m_options),
        },
        hostWindow, desktop, sessionExecution, *sound);

    // From this point an active session exists and failures belong to its
    // finalization path. DesktopRunLoop converts runtime exceptions to a typed
    // HostFailure result after retiring presentation callbacks and audio.
    sessionPrepared = true;
    SessionRunResult runResult = runLoop.execute();

    return finalizeSessionRun({
        .evidence = evidencePlan,
        .plan = sessionPlan,
        .quality = quality,
        .tracking = trackingPipeline,
        .session = sessionRuntime,
        .runResult = runResult,
    });
    } catch (const std::exception& e) {
        if (sessionPrepared) throw;
        // All presentation/session owners above have already unwound here.
        // TrackingPipeline shutdown is idempotent, so this explicit call both
        // retires a started recording and makes startup finalization visible.
        const RecordingFinalization& recordingFinalization =
            trackingPipeline.shutdown();
        std::fprintf(stderr,
                     "[mdojoxr] desktop preparation failed: %s; recording finalization %s\n",
                     e.what(), recordingFinalizationStatusName(recordingFinalization.status));
        return 1;
    }
}

}  // namespace mdojo
