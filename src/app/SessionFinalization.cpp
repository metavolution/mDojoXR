#include "app/SessionFinalization.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <nlohmann/json.hpp>

#include "app/FinalizedRecording.h"
#include "app/OperationalFailure.h"
#include "app/RunTermination.h"
#include "app/ScreenshotReviewBinding.h"
#include "app/SessionOutcomeInputFactory.h"
#include "app/SessionRunContextFactory.h"
#include "movement/SessionGrade.h"
#include "persistence/ReinterpretationBundleWriter.h"
#include "persistence/SessionOutcome.h"
#include "persistence/SidecarFile.h"
#include "session/SessionSnapshot.h"

namespace mdojo {
namespace {

void reportRecordingFinalizationException(OperationalFailure& firstFailure,
                                         const char* operation,
                                         const char* message) noexcept {
    // Copy before the exception expires. Recording health remains separate
    // from host termination; record() cannot replace an earlier run cause.
    firstFailure.record(OperationalFailureStage::SessionFinalization, message, operation);
    std::fprintf(stderr, "[mdojoxr] recording %s failed: %s\n", operation, message);
}

FinalizedRecording finalizeRunRecording(TrackingPipeline& tracking,
                                       OperationalFailure& firstFailure) {
    const RecordingFinalization* receipt = nullptr;
    try {
        receipt = &tracking.shutdown();
    } catch (const std::exception& error) {
        reportRecordingFinalizationException(firstFailure, "shutdown", error.what());
    } catch (...) {
        reportRecordingFinalizationException(firstFailure, "shutdown",
                                             "unknown non-standard exception");
    }
    if (receipt == nullptr) {
        // Pipeline exceptions escape only after terminal receipt retention.
        // This second call reads that receipt; it retries no recorder/native IO.
        receipt = &tracking.shutdown();
    }
    try {
        return finalizeRecording(*receipt);
    } catch (const std::exception& error) {
        reportRecordingFinalizationException(firstFailure, "receipt-copy", error.what());
    } catch (...) {
        reportRecordingFinalizationException(firstFailure, "receipt-copy",
                                             "unknown non-standard exception");
    }
    // The binary may be intact, but the app failed to acquire its owned identity.
    // Withhold binding and let existing run policy decide failure/progression.
    return FinalizedRecording{
        .completedPath = {},
        .sessionId = 0,
        .framesWritten = 0,
        .status = RecordingFinalizationStatus::Failed,
        .failureStage = RecordingFailureStage::Finalize,
    };
}

void reportPresentationCpuStats(const SessionRunResult& result) {
    const auto& attempts = result.frameAttemptTimingStats;
    if (attempts.attempts() != 0) {
        std::printf("[mdojoxr] observed renderer attempts: %u attempted, %u recorded, "
                    "%u queue-accepted, %u interrupted\n",
                    attempts.attempts(), attempts.recorded(),
                    attempts.submitted(), attempts.interrupted());
    }
    constexpr std::array<const char*, 4> attemptNames{
        "submitted-attempt", "skipped-attempt", "recovery-attempt", "interrupted-attempt"};
    for (std::size_t i = 0; i < attemptNames.size(); ++i) {
        const auto& stats = attempts.total(static_cast<FrameAttemptCpuCategory>(i));
        if (stats.frames() == 0) continue;
        std::printf("[mdojoxr] CPU %s: %u samples, avg %.2fms, p95 %.2fms, max %.2fms\n",
                    attemptNames[i], stats.frames(), stats.averageMs(),
                    stats.percentileMs(95.0), stats.maxMs());
    }
    // Parent phases explicitly say inclusive. These are separate observations,
    // not an additive partition and not GPU timings or physical display times.
    for (std::size_t i = 0; i < mgfx::vk::kFrameCpuPhaseCount; ++i) {
        const auto phase = static_cast<mgfx::vk::FrameCpuPhase>(i);
        const auto& stats = result.submittedFramePhaseStats.phase(phase);
        if (stats.frames() == 0) continue;
        std::printf("[mdojoxr] submitted CPU %s: %u families, avg %.2fms, "
                    "p95 %.2fms, max %.2fms\n",
                    mgfx::vk::frameCpuPhaseName(phase), stats.frames(),
                    stats.averageMs(), stats.percentileMs(95.0), stats.maxMs());
    }
    constexpr std::array<const char*, 3> hostNames{
        "host-quality-service", "host-recovery-service", "host-xr-frame-begin"};
    for (std::size_t i = 0; i < hostNames.size(); ++i) {
        const auto operation = static_cast<HostPresentationOperation>(i);
        const auto& stats = attempts.hostOperation(operation);
        const auto interrupted = attempts.hostInterrupted(operation);
        if (stats.frames() == 0 && interrupted == 0) continue;
        std::printf("[mdojoxr] CPU %s: %u completed scopes, %u interrupted, "
                    "avg %.2fms, p95 %.2fms, max %.2fms\n",
                    hostNames[i], stats.frames(), interrupted, stats.averageMs(),
                    stats.percentileMs(95.0), stats.maxMs());
    }
}

}  // namespace

int finalizeSessionRun(SessionFinalizationInput in) {
    // Publish the retained cause before any recorder/sidecar operation can
    // fail. Hosts copy this receipt before native errors or borrowed tracking
    // diagnostics expire; finalization only reports it, never reclassifies it
    // or uses cleanup evidence to rewrite durable session termination.
    const OperationalFailure& failure = in.runResult.firstOperationalFailure;
    if (failure.present()) {
        std::fprintf(stderr,
                     "[mdojoxr] first operational failure: stage=%s result-kind=%s "
                     "result=%d native-stage=%u message=%s detail=%s text-truncated=%d\n",
                     operationalFailureStageName(failure.stage),
                     operationalResultKindName(failure.resultKind),
                     static_cast<int>(failure.result),
                     static_cast<unsigned>(failure.nativeStage),
                     failure.message.data(), failure.detail.data(),
                     static_cast<int>(failure.textTruncated));
    }

    const bool replayRun =
        in.plan.interpretationKind == SessionInterpretationKind::CurrentRuntimeReinterpretation;
    // Finalization consumes only copied run facts plus the durable owners.
    // No finalization path borrows the retired/reconstructed renderer island.
    const DojoSceneAssetStatus& sceneAssetStatus = in.runResult.sceneAssets;
    ScreenshotEvidence& screenshotEvidence = in.runResult.screenshotEvidence;
    const PresentationOutcomeSummary& presentation = in.runResult.presentation;
    const TrackingSourceContinuity& sourceContinuity = in.runResult.sourceContinuity;

    // Finalization flushes the last chunk, so the recording becomes eligible
    // for per-recording sidecars only after a clean shutdown. A failed stream
    // deliberately falls back to session-directory sidecars instead of making
    // partial bytes look like a complete research artifact.
    const FinalizedRecording recording = finalizeRunRecording(
        in.tracking, in.runResult.firstOperationalFailure);
    const std::string& recordingPath = recording.completedPath;
    std::optional<PresentationEvidence> presentationEvidence =
        bindPublishedScreenshotEvidence(
            screenshotEvidence, in.evidence.screenshot.path,
            screenshotEvidence.targetFrame(),
            !recordingPath.empty() && recording.sessionId != 0);
    const RunFinalization finalization = finalizeRun(
        in.runResult.terminationReason, in.runResult.hostFailure, recording.failed(),
        in.plan.termination.recordingRequired,
        in.runResult.presentationRetirement.failed());
    if (recording.failed()) {
        std::fprintf(stderr,
                     "[mdojoxr] recording failed during %s; session sidecars will not attach to it\n",
                     recordingFailureStageName(recording.failureStage));
    }
    if (finalization.requiredRecordingFailure && !finalization.hostFailure) {
        std::fprintf(stderr,
                     "[mdojoxr] required recording finalization failed; session marked recording-failed\n");
    }

    // Session exit — copy the last committed domain value ONCE, then feed every
    // final consumer from it. A failed later update may have mutated the game;
    // finalization must not project that partial state again.
    const SessionSnapshot session = in.session.finalSnapshot();
    const SessionRunContext runContext = makeSessionRunContext({
        .plan = in.plan,
        .trackingLaunch = in.tracking.launchFacts(),
        .guidedReachCalibration = in.tracking.guidedReachCalibrationSummary(),
        .terminationReason = finalization.terminationReason,
        .sceneAssets = sceneAssetStatus,
        .quality = in.quality,
        .graphicsQuality = &in.runResult.graphicsQuality,
        .timing = in.session.timing(),
        .presentation = presentation,
        .presentationRetirement = in.runResult.presentationRetirement,
        .firstOperationalFailure = &in.runResult.firstOperationalFailure,
        .effectiveMeshAmbientProbe = in.runResult.effectiveMeshAmbientProbe,
        .screenshotEvidenceStatus = screenshotEvidence.statusName(),
        .screenshotEvidenceDetail = screenshotEvidence.detailName(),
        .recordingFinalization = recording.status,
        .recordedTrackingFrames = recording.framesWritten,
        .completedSessionSteps = session.combat.frames,
        .sourceContinuity = sourceContinuity,
    });
    const AchievementSet sessionAchievements = in.session.achievements().unlocked();
    const SessionOutcomeResult outcome = writeSessionOutcome(makeSessionOutcomeInput({
        .session = session,
        .achievements = sessionAchievements,
        .context = runContext,
        .recording = recording,
        .sessionDir = in.evidence.sessionDir,
        .incompleteRun = finalization.incompleteRun(),
        .presentationEvidence = std::move(presentationEvidence),
    }));

    // The wall clock is presentation evidence only. Bind it to the same
    // completed binary recording and selected screenshot step; do not claim a
    // successful timed run from a timer prediction or an unconfirmed readback.
    bool timedEvidenceFailure = false;
    const auto& timed = in.runResult.desktopTimedTest;
    if (timed.enabled) {
        const bool recordingBound = recording.completed() && !recordingPath.empty() &&
            recording.sessionId != 0 && recording.framesWritten == session.combat.frames;
        const bool finiteTimes = std::isfinite(timed.firstConfirmedAfterStartSeconds) &&
            std::isfinite(timed.captureElapsedSeconds) && std::isfinite(timed.endElapsedSeconds);
        const bool timedSuccess = recordingBound && finiteTimes &&
            finalization.terminationReason == SessionTerminationReason::WallTimeLimit &&
            !finalization.shouldExitFailure() && timed.durationSeconds > 0 &&
            timed.captureAfterSeconds >= 0 && timed.captureAfterSeconds < timed.durationSeconds &&
            timed.firstConfirmedStep > 0 && timed.firstConfirmedStep <= timed.selectedStep &&
            timed.selectedStep <= session.combat.frames && timed.selectedStep == screenshotEvidence.targetFrame() &&
            timed.firstConfirmedAfterStartSeconds >= 0 &&
            timed.captureElapsedSeconds >= timed.captureAfterSeconds &&
            timed.captureElapsedSeconds < timed.durationSeconds &&
            timed.endElapsedSeconds >= timed.durationSeconds && timed.captureConfirmed && screenshotEvidence.succeeded();
        bool published = false;
        if (recordingBound && finiteTimes) {
            try {
                const nlohmann::json receipt = {
                    {"schema", "mdojoxr.desktop-timed-capture.v1"},
                    {"clockScope", "steady-clock-since-first-confirmed-presentation"},
                    {"recordingSessionId", recording.sessionId}, {"frames", session.combat.frames},
                    {"requestedDurationSeconds", timed.durationSeconds},
                    {"requestedCaptureAfterSeconds", timed.captureAfterSeconds},
                    {"firstConfirmedStep", timed.firstConfirmedStep},
                    {"firstConfirmedAfterStartSeconds", timed.firstConfirmedAfterStartSeconds},
                    {"selectedStep", timed.selectedStep}, {"captureElapsedSeconds", timed.captureElapsedSeconds},
                    {"endElapsedSeconds", timed.endElapsedSeconds}, {"captureConfirmed", timed.captureConfirmed},
                    {"terminationReason", sessionTerminationReasonName(finalization.terminationReason)},
                    {"screenshotStatus", screenshotEvidence.statusName()}};
                published = writeSidecarText(recordingPath + ".desktop-timing.json", receipt.dump() + "\n");
            } catch (const std::exception&) {
                published = false;
            }
        }
        timedEvidenceFailure = !timedSuccess || !published;
        if (timedEvidenceFailure)
            std::fprintf(stderr,"[mdojoxr] desktop timed capture incomplete or timing receipt could not be bound/published\n");
    }

    bool reinterpretationBundleFailure = false;
    if (replayRun && in.evidence.saveReinterpretation) {
        const ReinterpretationBundleResult bundle = writeReinterpretationBundle({
            .sessionDir = in.evidence.sessionDir,
            .replayIdentity = in.plan.replayIdentity,
            .combat = session.combat,
            .movement = session.movement,
            .achievements = sessionAchievements,
            .context = runContext,
        });
        reinterpretationBundleFailure = !bundle.written;
        if (bundle.written) {
            std::printf("[mdojoxr] reinterpretation bundle committed: %s\n",
                        bundle.manifestPath.c_str());
        } else {
            std::fprintf(stderr,
                         "[mdojoxr] requested reinterpretation bundle could not be committed\n");
        }
    }

    if (outcome.writes.allSkippedForReplay) {
        std::printf(
            "[mdojoxr] current-runtime reinterpretation complete — originating sidecars and career unchanged\n");
    } else if (!outcome.allWritesSucceeded) {
        // After publication admission, the boundary attempts every sidecar
        // even after a write failure. Admission failures withhold the whole set.
        // Report which artifacts were not published for this attempt so an operator
        // can recover the still-valid recording or remaining sidecars without
        // inferring the cause from one aggregate exit status.
        std::fprintf(stderr, "[mdojoxr] incomplete session sidecars:");
        if (!outcome.writes.combat) std::fprintf(stderr, " combat");
        if (!outcome.writes.movement) std::fprintf(stderr, " movement");
        if (!outcome.writes.achievements) std::fprintf(stderr, " achievements");
        if (!outcome.writes.context) std::fprintf(stderr, " context");
        if (!outcome.writes.manifest) std::fprintf(stderr, " outcome-manifest");
        if (outcome.writes.recordingBindingInvalid) {
            std::fprintf(stderr, " invalid-recording-binding(publication-withheld)");
        }
        if (outcome.writes.manifestInvalidationFailed) {
            std::fprintf(stderr, " receipt-invalidation-failed(publication-withheld)");
        }
        if (outcome.writes.manifestSkippedForFrameCountMismatch) {
            std::fprintf(stderr, " frame-count-mismatch(raw=%llu,steps=%u)",
                         static_cast<unsigned long long>(recording.framesWritten),
                         session.combat.frames);
        }
        if (outcome.writes.presentationEvidence == false &&
            screenshotEvidence.requested() && screenshotEvidence.succeeded()) {
            std::fprintf(stderr, " presentation-evidence");
        }
        if (!outcome.writes.career) std::fprintf(stderr, " career");
        std::fprintf(stderr, "\n");
    }
    if (outcome.writes.careerSkippedForMixedTrackingSource) {
        std::printf("[mdojoxr] career unchanged — mixed tracking sources are review-only\n");
    }
    if (outcome.writes.careerSkippedForResearchExercise) {
        std::printf("[mdojoxr] career unchanged — modeled arcade melee is research-only\n");
    }
    if (!finalization.incompleteRun() && outcome.career.newBestCombo) {
        std::printf("[mdojoxr] NEW CAREER-BEST COMBO: %u (session #%u)\n",
                    outcome.career.profile.bestComboEver,
                    outcome.career.profile.sessionsPlayed);
    }
    // Movement-pillar progression: a new career-best grade is the wellness
    // counterpart to the combo line -- the player's best-ever movement session.
    if (!finalization.incompleteRun() && outcome.career.newBestGrade) {
        std::printf("[mdojoxr] NEW CAREER-BEST GRADE: %u/5 stars (session #%u)\n",
                    outcome.career.profile.bestSessionStars,
                    outcome.career.profile.sessionsPlayed);
    }
    // Career-first unlocks (replay runs never set these: SessionOutcome's
    // replay guard skips the merge, leaving the mask zero). The mask only
    // ever carries bits achievementBit() produced from valid ids, so every
    // set bit maps back to a labeled AchievementId.
    for (uint32_t bit = 0; !finalization.incompleteRun() && bit < 32; ++bit) {
        if (outcome.career.firstUnlockedMask & (1u << bit)) {
            std::printf("[mdojoxr] NEW CAREER ACHIEVEMENT: %s\n",
                        achievementLabel(static_cast<AchievementId>(bit)));
        }
    }

    // Session grade: the three movement-truth pillars (reach coverage, hand
    // symmetry, swing smoothness) synthesised into one actionable verdict plus
    // the weakest dimension to train next (movement/SessionGrade.h). Derived
    // from the SAME session movement snapshot the sidecar persisted — not re-read —
    // so the live takeaway and report_session.py can never disagree.
    const SessionGrade grade = gradeSession(session.movement);
    if (grade.assessedPillars == 0) {
        std::printf("[mdojoxr] session grade: unassessed (0/%u pillars) — training focus unchanged\n",
                    kSessionGradePillarCount);
    } else {
        std::printf("[mdojoxr] session grade: %u/5 stars (%.0f%%; %s, %u/%u pillars) — next focus: %s\n",
                    grade.stars, grade.score01 * 100.0f, sessionGradeAssessmentName(grade),
                    grade.assessedPillars, kSessionGradePillarCount, sessionFocusLabel(grade.focus));
    }

    const BasicDrillSessionSummary& drill = session.combat.basicDrill;
    if (drill.available) {
        std::printf(
            "[mdojoxr] basic drill: %u completed, focus %s %.0f%%, "
            "actions target/defense %u/%u, curriculum credits %u/%u (+%u adaptive), "
            "final %s target %u/%u defense %u/%u\n",
            drill.completedDrills, basicDrillFocusName(drill.focus),
            drill.focusStrength01 * 100.0f, drill.targetActions, drill.defenseActions,
            drill.targetCurriculumCredits, drill.defenseCurriculumCredits,
            drill.adaptiveBonusCredits, basicDrillPhaseName(drill.finalPhase),
            drill.phaseTargetCredits, drill.phaseTargetGoal,
            drill.phaseDefenseCredits, drill.phaseDefenseGoal);
    }

    if (in.runResult.acceptedStepCadenceStats.frames() > 0) {
        std::printf("[mdojoxr] accepted-step cadence: %u intervals, avg %.2fms, "
                    "p50 %.2fms, p95 %.2fms, p99 %.2fms, max %.2fms\n",
                    in.runResult.acceptedStepCadenceStats.frames(), in.runResult.acceptedStepCadenceStats.averageMs(),
                    in.runResult.acceptedStepCadenceStats.percentileMs(50.0), in.runResult.acceptedStepCadenceStats.percentileMs(95.0),
                    in.runResult.acceptedStepCadenceStats.percentileMs(99.0), in.runResult.acceptedStepCadenceStats.maxMs());
    }
    const FrameStats& submittedStats = in.runResult.submittedFrameStats.stats();
    if (submittedStats.frames() > 0) {
        std::printf("[mdojoxr] submitted-frame stats: %u submissions, avg %.2fms, "
                    "p50 %.2fms, p95 %.2fms, p99 %.2fms, max %.2fms\n",
                    submittedStats.frames(), submittedStats.averageMs(),
                    submittedStats.percentileMs(50.0), submittedStats.percentileMs(95.0),
                    submittedStats.percentileMs(99.0), submittedStats.maxMs());
    }
    const FrameStats& phaseFenceWait = in.runResult.submittedFramePhaseStats.fenceWait();
    if (phaseFenceWait.frames() > 0) {
        const auto phase = [](const FrameStats& stats) {
            return std::array<double, 2>{stats.averageMs(), stats.percentileMs(95.0)};
        };
        const auto fenceWait = phase(phaseFenceWait);
        const auto acquire = phase(in.runResult.submittedFramePhaseStats.acquire());
        const auto prepare = phase(in.runResult.submittedFramePhaseStats.prepare());
        const auto record = phase(in.runResult.submittedFramePhaseStats.record());
        const auto submit = phase(in.runResult.submittedFramePhaseStats.submit());
        const auto present = phase(in.runResult.submittedFramePhaseStats.present());
        std::printf("[mdojoxr] submitted-frame phase stats: %u samples, "
                    "fence avg/p95 %.2f/%.2fms, acquire %.2f/%.2fms, "
                    "prepare %.2f/%.2fms, record %.2f/%.2fms, "
                    "submit %.2f/%.2fms, present %.2f/%.2fms\n",
                    phaseFenceWait.frames(),
                    fenceWait[0], fenceWait[1], acquire[0], acquire[1],
                    prepare[0], prepare[1], record[0], record[1],
                    submit[0], submit[1], present[0], present[1]);
    }
    reportPresentationCpuStats(in.runResult);
    const auto& gpuStats = in.runResult.frameAttemptTimingStats.gpu();
    if (in.runResult.frameAttemptTimingStats.gpuStatus() != mgfx::vk::GpuTimingStatus::Disabled ||
        gpuStats.seriesCount() != 0) {
        std::printf("[mdojoxr] GPU renderer timing: %s, %zu series, %u excess-series samples dropped\n",
                    mgfx::vk::gpuTimingStatusName(in.runResult.frameAttemptTimingStats.gpuStatus()),
                    gpuStats.seriesCount(), gpuStats.dropped());
    }
    for (std::size_t i = 0; i < gpuStats.seriesCount(); ++i) {
        const auto& series = gpuStats.series(i);
        const auto& identity = series.identity;
        std::printf("[mdojoxr] retired GPU renderer interval: device %llu renderer %llu "
                    "presentation %llu tier %u views %u extent %ux%u, %u samples (%u unavailable), ",
                    static_cast<unsigned long long>(series.device),
                    static_cast<unsigned long long>(identity.workload.renderer),
                    static_cast<unsigned long long>(identity.presentation),
                    identity.workload.qualityTier, identity.workload.views, identity.width, identity.height,
                    series.durations.frames(), series.unavailable);
        if (series.durations.frames() == 0) {
            std::printf("duration unavailable\n");
        } else {
            std::printf("avg %.2fms p50 %.2fms p95 %.2fms p99 %.2fms max %.2fms\n",
                        series.durations.averageMs(), series.durations.percentileMs(50.0),
                        series.durations.percentileMs(95.0), series.durations.percentileMs(99.0),
                        series.durations.maxMs());
        }
    }

    const HudModel& finalHud = in.session.finalHud();
    const bool screenshotFailure = screenshotEvidence.requested() &&
                                   !screenshotEvidence.succeeded();
    if (screenshotEvidence.requested()) {
        if (screenshotEvidence.succeeded()) {
            std::printf("[mdojoxr] screenshot published: %s\n",
                        in.evidence.screenshot.path.c_str());
        } else {
            std::fprintf(stderr, "[mdojoxr] screenshot unavailable: %s (%s)\n",
                         screenshotEvidence.statusName(), screenshotEvidence.detailName());
        }
    }
    std::printf("[mdojoxr] presentation outcomes: %u submitted, %u confirmed, "
                "%u submitted/recreated, %u zero-extent skips, %u pre-submit recreate skips, "
                "%u target-rebuild skips, %u image-unavailable skips, "
                "%u submitted/recreation-deferred\n",
                presentation.submittedFrames, presentation.confirmedFrames,
                presentation.submittedRecreatedFrames, presentation.skippedZeroExtentFrames,
                presentation.skippedSwapchainRecreatedFrames,
                presentation.skippedRenderTargetRebuildFrames,
                presentation.skippedImageUnavailableFrames,
                presentation.submittedRecreationDeferredFrames);
    std::printf("[mdojoxr] %s after %u completed session steps (%llu live XR-tracked, "
                "score %u, deflections %u, drones destroyed %u, bolts taken %u, "
                "best combo %u, achievements %zu, career sessions %u)\n",
                finalization.hostFailure ? "host-failure finalization"
                                          : finalization.recorderFailure
                                                ? "recording-failed finalization"
                                                : finalization.presentationRetirementFailure
                                                      ? "presentation-retirement-failed finalization"
                                                      : "clean exit",
                session.combat.frames,
                static_cast<unsigned long long>(in.tracking.liveTrackedFrames()),
                finalHud.score, finalHud.deflections, session.combat.dronesDestroyed,
                finalHud.hitsTaken, finalHud.bestCombo,
                in.session.achievements().unlocked().count,
                outcome.career.profile.sessionsPlayed);
    if (!outcome.allWritesSucceeded) {
        std::fprintf(stderr,
                     "[mdojoxr] session completed, but persistence publication was incomplete\n");
    }
    // A caught host exception is never a successful process outcome, even
    // when its independent finalization path preserved every review artifact.
    return (finalization.shouldExitFailure() || screenshotFailure || timedEvidenceFailure ||
            reinterpretationBundleFailure || sessionOutcomeExitCode(outcome) != 0) ? 1 : 0;
}

}  // namespace mdojo
