#include "app/QuestApp.h"

#include <cstdio>
#include <exception>
#include <memory>
#include <utility>

#include "app/AudioEngineConfigResolver.h"
#include "app/DojoPresentationGenerationConfigResolver.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/QuestAutomatedCompletion.h"
#include "app/QuestHostLifecycle.h"
#include "app/QuestPresentationRecovery.h"
#include "app/QuestPresentationRuntime.h"
#include "app/QuestRunLoop.h"
#include "app/QuestSplashFramePump.h"
#include "app/Room03bSelection.h"
#include "app/Room03b2Selection.h"
#include "app/SessionExecution.h"
#include "app/SessionFinalization.h"
#include "app/SessionRunPreparation.h"
#include "app/SessionRuntime.h"
#include "app/TrackingPipelineConfigResolver.h"
#include "audio/AudioEngineFactory.h"
#include "gameplay/GameSystemFactory.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/XRError.h"
#include "render/WorldRenderContract.h"
#include "tracking/TrackingPipeline.h"
#include "training/SanctuaryFocusHarmony.h"
#include "xr/RebindableXRTrackingSource.h"

#if defined(MDOJO_HAS_PROC2B) && __has_include("render/procedural2B/Room03BComposition.h") && \
    __has_include("render/procedural2B/Room03B2Composition.h")
#define MDOJO_QUEST_APP_HAS_PROC2B_PREWARM 1
#include "render/procedural2B/Room03BComposition.h"
#include "render/procedural2B/Room03B2Composition.h"
#else
#define MDOJO_QUEST_APP_HAS_PROC2B_PREWARM 0
#endif

namespace mdojo {
namespace {

QuestPresentationRecipe makeQuestPresentationRecipe(
    const AppOptions& options, const ResolvedGraphicsQuality& graphics,
    const std::string& hudFontPath) {
    QuestPresentationRecipe recipe;
    recipe.enableValidation = false;
    recipe.automatedTest = options.questAutomatedTest;
    recipe.diagnosticHeadYaw = questDiagnosticHeadYaw(options.questDiagnosticView);
    recipe.diagnosticHeadYawStartSeconds = kQuestDiagnosticViewSettleSeconds;
    recipe.diagnosticPose = questDiagnosticPose(options.questDiagnosticView);
    recipe.spatialDiagnosticView = questDiagnosticSpatialView(options.questDiagnosticView);
    recipe.eyeRenderScale = options.questEyeRenderScale;
    recipe.frameLoop.gpuTiming = options.gfxProfile != GfxProfileMode::Off || options.questLiveFrameTrace;
    recipe.generation = resolveDojoPresentationGenerationConfig(
        options,
        DojoPresentationGenerationRequest{
            .graphics = graphics,
            .hudEnabled = !hudFontPath.empty(),
            .hudFontPath = hudFontPath,
            .hudFontPixelHeight = 36.0f,
        });
    recipe.eyeResolution = resolveQuestEyeResolution(
        options.questEyeResolution, recipe.generation.roomAssetPath);
    recipe.adaptiveRefresh = options.xrRefreshAuto;
    recipe.foveationMode = options.questFoveation;
    recipe.foveationExplicit = options.questFoveationExplicit;
    recipe.liveCaptureActive = questLiveCaptureActive(options.questCaptureAfterSeconds);
    recipe.displayRefreshRateHz = options.questDisplayRefreshHz;
    recipe.pipelineCachePath = options.pipelineCachePath;
    if (recipe.adaptiveRefresh) {
        return resolveQuestPresentationRecipe(std::move(recipe));
    }
    const QuestFoveationPlan foveationPlan = resolveQuestFoveationPlan(
        options.questFoveation,
        recipe.generation.roomAssetPath,
        graphics,
        recipe.eyeResolution,
        recipe.eyeRenderScale,
        recipe.generation.sceneRenderScale);
    recipe.fragmentDensityRequest = foveationPlan.fragmentDensityRequest;
    recipe.fixedFoveation = foveationPlan.fixedFoveation;
    return recipe;
}

[[nodiscard]] QuestSplashPumpOutcome<void> prewarmProceduralWorldCpu(
    QuestHostLifecycle& host,
    const QuestPresentationRecipe& recipe) {
#if MDOJO_QUEST_APP_HAS_PROC2B_PREWARM
    const bool modern2B =
        findProc2BModernRoomByUri(recipe.generation.roomAssetPath) != nullptr;
    const bool legacy2B =
        !modern2B && isProcedural2BRoomUri(recipe.generation.roomAssetPath);
    if (modern2B || legacy2B) {
        const WorldRenderContract contract =
            resolveWorldRenderContract(recipe.generation);
        const bool allowSelectiveUnlit =
            contract.engineConfig.texturedUnlitMaterials &&
            contract.engineConfig.inlineUnlitMaterials;
        const std::string uri = recipe.generation.roomAssetPath;
        const DojoSceneProfile profile = contract.sceneProfile;
        return runQuestSplashFramePump(
            [uri, profile, allowSelectiveUnlit, modern2B]() {
                if (modern2B) {
                    (void)procedural2B::compileRoom03B2Composition(
                        uri, profile, allowSelectiveUnlit);
                } else {
                    (void)procedural2B::compileRoom03BComposition(
                        uri, profile, allowSelectiveUnlit,
                        procedural2B::Room03BCompileMode::Runtime);
                }
            },
            [&host]() {
                host.pollEvents(4);
                return !host.exitRequested();
            },
            []() {
                // XrSession is constructed synchronously after CPU prewarm inside
                // QuestPresentationRuntime on the main thread; return an idle receipt.
                return mgfx::vk::XRFrameReceipt{};
            });
    }
#else
    (void)host;
    (void)recipe;
#endif
    QuestSplashPumpOutcome<void> outcome{};
    outcome.completed = true;
    return outcome;
}

}  // namespace

QuestRunReport QuestApp::run(QuestHostLifecycle& host,
                            void* androidVm,
                            void* androidActivity) {
    const AppOptions& options = m_config.options;
    QuestRunReport report;
    OperationalFailureStage stage = OperationalFailureStage::PresentationPreparation;
    const char* operation = nullptr;
    try {
        // Phase 1: Presentation & Session Preparation
        validateQuestDiagnosticLaunchOptions(options);
        const bool room03b2Selected = isProcedural2B2RoomUri(options.roomAsset);
        const GraphicsQualityResolution quality = describeGraphicsQuality(m_config.graphics);
        const QuestPresentationRecipe presentationRecipe =
            makeQuestPresentationRecipe(options, m_config.graphics, m_config.hudFontPath);

        // Pre-warm pure-CPU Procedural 2B surface bakes and world synthesis off the
        // main Quest thread while pumping host lifecycle events before initializing
        // Vulkan/OpenXR and executing synchronous GPU Engine::adopt(...) on main thread.
        const QuestSplashPumpOutcome<void> prewarmOutcome =
            prewarmProceduralWorldCpu(host, presentationRecipe);
        if (prewarmOutcome.hasXRFailure()) {
            const auto& xrReceipt = *prewarmOutcome.xrFailure;
            report.failOperation(
                OperationalFailureStage::OpenXRFramePreparation,
                "OpenXR splash frame failed",
                nullptr,
                OperationalResultKind::OpenXR,
                xrReceipt.nativeResult,
                static_cast<std::uint32_t>(xrReceipt.failureStage));
            return report;
        }
        if (prewarmOutcome.stoppedByLifecycle) {
            report.hasActiveTermination = true;
            report.activeTermination = SessionTerminationReason::WindowClosed;
            report.exitStatus = 0;
            return report;
        }

        // The presentation island must exist before TrackingPipeline so the
        // latter can borrow the *same* graphics-backed XrSession adapter.
        auto presentation = std::make_unique<QuestPresentationRuntime>(
            androidVm, androidActivity, presentationRecipe);

        // TrackingPipeline borrows one stable adapter for the complete run.
        // Whole-XR-island recovery may replace the native source behind it,
        // but never leaves canonical tracking with a dangling XrSession-backed
        // pointer or requires construction of a second session.
        RebindableXRTrackingSource trackingBinding(presentation->trackingSource());
        QuestPresentationRecovery presentationRecovery(
            androidVm, androidActivity, trackingBinding);

        stage = OperationalFailureStage::SessionPreparation;
        TrackingPipeline tracking(resolveTrackingPipelineConfig(
            options, options.questAutomatedTest ? nullptr : &trackingBinding));

        const SessionRunPreparation prepared = prepareSessionRun(options, tracking);
        if (prepared.failure ==
            SessionRunPreparationFailure::RequestedReplayUnavailable) {
            std::fprintf(stderr,
                         "[mdojoxr] Quest replay failed before session startup\n");
            // The returned report outlives tracking. Its fixed-storage owner
            // copies the load cause now and marks any diagnostic truncation.
            report.failOperation(stage, "requested replay unavailable",
                                 tracking.replayLoadError());
            return report;
        }
        if (prepared.recording.attempted && !prepared.recording.started) {
            std::fprintf(stderr, "[mdojoxr] Quest recording %s%s\n",
                         TrackingPipeline::recordingStartStatusName(
                             prepared.recording.status),
                         prepared.recording.blocksRun
                             ? " — required capture aborting"
                             : " — continuing without session file");
        }
        if (!prepared.ready()) {
            report.failOperation(
                stage, "required recording unavailable",
                TrackingPipeline::recordingStartStatusName(prepared.recording.status));
            return report;
        }

        const SessionEvidencePlan& evidencePlan = prepared.evidence;
        const SessionRunPlan& sessionPlan = prepared.plan;

        std::printf(
            "[mdojoxr] Quest session: source=%s graphics=%.*s/%.*s renderer=%.*s "
            "room=%s saber=%s\n",
            trackingStartupSourceName(tracking.startupSource()),
            static_cast<int>(m_config.graphics.profileName().size()),
            m_config.graphics.profileName().data(),
            static_cast<int>(m_config.graphics.detailName().size()),
            m_config.graphics.detailName().data(),
            static_cast<int>(quality.effective.size()), quality.effective.data(),
            dojoRoomAssetStateName(presentation->sceneAssetStatus().room),
            dojoSaberAssetStateName(presentation->sceneAssetStatus().saber));
        std::printf("[mdojoxr] %s — %s\n",
                    sessionPlan.focusPlan.title,
                    sessionPlan.focusPlan.directive.c_str());
        if (room03b2Selected) {
            if (const auto baseRecipe = room03b2::parse(options.roomAsset)) {
                const auto harmonized =
                    harmonizeSanctuaryRecipe(*baseRecipe, sessionPlan.focusPlan);
                char harmonyLine[kSanctuaryHarmonySummaryCap] = {};
                if (formatSanctuaryHarmonySummary(sessionPlan.focusPlan, harmonized,
                                                  harmonyLine, sizeof(harmonyLine))) {
                    std::printf("%s\n", harmonyLine);
                }
            }
        }

        SessionRuntime session(makeGameSystem(sessionPlan.gameSystem));
        SessionExecution execution(tracking, session);

        // The cue/synth/device stack is shared with desktop. On Quest the
        // vendored miniaudio backend selects AAudio/OpenSL at runtime and
        // falls back to NullAudioEngine when unavailable.
        std::unique_ptr<audio::AudioEngine> sound =
            audio::makeAudioEngine(resolveAudioEngineConfig(options));
        std::printf("[mdojoxr] Quest audio backend: %s\n", sound->backendName());

        QuestRunLoop loop(
            QuestRunLoopConfig{
                .termination = sessionPlan.termination,
                .objective = sessionPlan.objective,
                .automatedTest = options.questAutomatedTest,
                .profileWindows = options.questProfileWindows,
                .runSeconds = options.questRunSeconds,
                .captureAfterSeconds = options.questCaptureAfterSeconds,
                .automationRunToken = options.questAutomationRunToken,
                .screenshotFrame = evidencePlan.screenshot.targetFrame,
                .screenshotPath = options.screenshotPath,
                .gfxProfile = options.gfxProfile,
                .gfxProfileReportPath = options.gfxProfileReportPath.empty()
                    ? options.sessionDir + "/gfx-profile.json" : options.gfxProfileReportPath,
                .frameTrace = options.questFrameTrace,
                .liveFrameTrace = options.questLiveFrameTrace,
                .frameTracePath = options.sessionDir + "/frame-trace.json",
                .liveTimingReportPath = options.sessionDir + "/live-timing.json",
            },
            host, presentation, presentationRecovery, execution, *sound);

        stage = OperationalFailureStage::SessionExecution;
        SessionRunResult runResult = loop.execute();
        report.firstFailure = runResult.firstOperationalFailure;
        report.hasActiveTermination = true;
        report.activeTermination = runResult.terminationReason;
        report.retirement = runResult.presentationRetirement;

        stage = OperationalFailureStage::SessionFinalization;
        report.finalizationAttempted = true;
        try {
            report.exitStatus = finalizeSessionRun({
                .evidence = evidencePlan,
                .plan = sessionPlan,
                .quality = quality,
                .tracking = tracking,
                .session = session,
                .runResult = runResult,
            });
        } catch (...) {
            // Finalization may have contained an earlier recording exception.
            // Copy that first cause before runResult unwinds and the outer host
            // catch observes a later publication exception.
            report.firstFailure = runResult.firstOperationalFailure;
            throw;
        }
        report.firstFailure = runResult.firstOperationalFailure;
        report.finalizationCompleted = true;
        // A last-frame failure is operational, not permission to relabel a
        // completed session or suppress its valid recording/finalization.
        if (runResult.xrFrameFailure) report.exitStatus = 1;
        if (options.questAutomatedTest) {
            operation = "quest-completion-publication";
            publishQuestAutomatedCompletion(
                options, session, runResult, *presentation, stage, report);
        }
        return report;
    } catch (const mgfx::vk::VulkanError& error) {
        report.failOperation(stage, error.what(), operation,
                             OperationalResultKind::Vulkan,
                             static_cast<std::int32_t>(error.result()));
        std::fprintf(stderr, "[mdojoxr] Quest %s failed: %s\n",
                     operationalFailureStageName(stage), error.what());
    } catch (const mgfx::vk::XRError& error) {
        report.failOperation(stage, error.what(), operation,
                             OperationalResultKind::OpenXR, error.result());
        std::fprintf(stderr, "[mdojoxr] Quest %s failed: %s\n",
                     operationalFailureStageName(stage), error.what());
    } catch (const std::exception& error) {
        report.failOperation(stage, error.what(), operation);
        std::fprintf(stderr,
                     "[mdojoxr] Quest %s failed: %s\n",
                     operationalFailureStageName(stage), error.what());
    } catch (...) {
        report.failOperation(stage, "unknown non-standard exception", operation);
        std::fprintf(stderr,
                     "[mdojoxr] Quest %s failed: unknown non-standard exception\n",
                     operationalFailureStageName(stage));
    }
    return report;
}

}  // namespace mdojo
