// Contract: persistence/SessionOutcome.h — the single end-of-run persistence
// step. Verifies the three shapes the header documents: raw summaries are
// stamped with the loop's frame/time truth before writing, sidecars land
// beside the recording when one exists (else in the session dir), and the
// career profile is read-merged-written so progression accumulates across
// runs.
//
// Takes one argument: a scratch session directory (wiped at start, so the
// cross-run career accumulation check starts from a known-empty career).

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

#include "persistence/SessionOutcome.h"

namespace {

using namespace mdojo;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

std::string slurp(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

bool checkTerminationReasonLabels() {
    struct Case {
        SessionTerminationReason reason;
        const char* expected;
    };
    for (const Case c : {
             Case{SessionTerminationReason::WindowClosed, "window-closed"},
             Case{SessionTerminationReason::FrameLimit, "frame-limit"},
             Case{SessionTerminationReason::SourceTimeLimit, "source-time-limit"},
             Case{SessionTerminationReason::WallTimeLimit, "wall-time-limit"},
             Case{SessionTerminationReason::RecordingFailed, "recording-failed"},
             Case{SessionTerminationReason::HostFailure, "host-failure"},
             Case{SessionTerminationReason::ReplayComplete, "replay-complete"},
             Case{SessionTerminationReason::GameplayComplete, "gameplay-complete"},
         }) {
        if (std::string(sessionTerminationReasonName(c.reason)) != c.expected) {
            return fail("termination reason label mismatch");
        }
    }
    return true;
}

bool checkLongestAssetProvenanceFitsContext() {
    SessionRunContext context;
    context.gameplayDerivationRevision = kGameplayDerivationRevision;
    context.movementDerivationRevision = kMovementDerivationRevision;
    const int roomWritten = std::snprintf(context.sceneRoomAsset,
                                          sizeof(context.sceneRoomAsset), "%s",
                                          "non-renderable-fallback");
    const int saberWritten = std::snprintf(context.sceneSaberAsset,
                                           sizeof(context.sceneSaberAsset), "%s",
                                           "non-renderable-fallback");
    bool fit = false;
    const std::string json = sessionRunContextJson(context, &fit);
    if (roomWritten != 23 || saberWritten != 23 || !fit ||
        json.find("\"sceneRoomAsset\": \"non-renderable-fallback\"") ==
                     std::string::npos ||
        json.find("\"sceneSaberAsset\": \"non-renderable-fallback\"") ==
                     std::string::npos) {
        return fail("longest asset-provenance state did not fit session context");
    }
    return true;
}

SessionOutcomeInput makeInput(const std::string& sessionDir) {
    SessionOutcomeInput in{};
    std::strncpy(in.combat.mode, "basic", sizeof(in.combat.mode) - 1);
    std::strncpy(in.combat.stage, "free-play", sizeof(in.combat.stage) - 1);
    in.combat.deflections = 4;
    in.combat.bestCombo   = 3;
    in.combat.holdsCompleted = 2;
    in.movement.reachEnvelopeCoverage01 = 0.72f;
    in.movement.reachTrackedSeconds      = 20.0f;
    in.movement.reachEvidenceSufficient  = true;
    in.movement.rightHandTravelM        = 2.2f;
    in.movement.leftHandTravelM         = 1.8f;
    in.movement.rightHandTrackedSeconds = 20.0f;
    in.movement.leftHandTrackedSeconds = 20.0f;
    in.movement.bilateralHandTrackedSeconds = 20.0f;
    in.movement.travelAsymmetryIndex    = 0.10f;
    in.movement.handSymmetryEvidenceSufficient = true;
    in.movement.flowSampleSeconds       = 6.0f;
    in.movement.flowSmoothness01        = 0.86f;
    in.movement.flowEvidenceSufficient   = true;
    std::strncpy(in.context.selectedMode, "wellness", sizeof(in.context.selectedMode) - 1);
    std::strncpy(in.context.objective, "cycles", sizeof(in.context.objective) - 1);
    in.context.objectiveGoal = 3;
    std::strncpy(in.context.campaignStartLevel, "none",
                 sizeof(in.context.campaignStartLevel) - 1);
    std::strncpy(in.context.carriedFocus, "smoothness",
                 sizeof(in.context.carriedFocus) - 1);
    std::strncpy(in.context.focusPolicyState, "confirmed",
                 sizeof(in.context.focusPolicyState) - 1);
    in.context.focusWarmUp = false;
    in.context.gameplayDerivationRevision = mdojo::kGameplayDerivationRevision;
    in.context.movementDerivationRevision = mdojo::kMovementDerivationRevision;
    in.context.tuningReachEmphasis = 0.25f;
    in.context.tuningSymmetryEmphasis = 0.50f;
    in.context.tuningSmoothnessEmphasis = 0.75f;
    in.context.sourceTimeLimitSeconds = 90;
    in.context.mockControllerDropout = true;
    in.context.mockHeadsetDropout = true;
    std::strncpy(in.context.recordingPolicy, "best-effort", sizeof(in.context.recordingPolicy) - 1);
    std::strncpy(in.context.recordingState, "completed", sizeof(in.context.recordingState) - 1);
    in.context.sourceElapsedSeconds = 7.5;
    in.context.rulesElapsedSeconds = 3.0;
    in.context.skippedSourceSeconds = 4.5;
    // This is the normal progression fixture: one source throughout. Mixed
    // source runs receive their own review-only eligibility contract below.
    in.context.trackingSourceTransitions = 0;
    in.context.trackingSourceMixed = false;
    std::strncpy(in.context.careerSourceEligibility, "eligible",
                 sizeof(in.context.careerSourceEligibility) - 1);
    in.context.presentationSubmittedFrames = 12;
    in.context.presentationConfirmedFrames = 10;
    in.context.presentationSubmittedRecreatedFrames = 2;
    in.context.presentationSkippedZeroExtentFrames = 3;
    in.context.presentationSkippedSwapchainRecreatedFrames = 4;
    in.context.presentationSkippedRenderTargetRebuildFrames = 5;
    std::strncpy(in.context.presentationRetirementStatus, "completed",
                 sizeof(in.context.presentationRetirementStatus) - 1);
    in.context.presentationRetirementResult = 0;
    std::strncpy(in.context.screenshotEvidenceStatus, "target-frame-skipped",
                 sizeof(in.context.screenshotEvidenceStatus) - 1);
    std::strncpy(in.context.screenshotEvidenceDetail, "target-frame-not-submitted",
                 sizeof(in.context.screenshotEvidenceDetail) - 1);
    in.context.terminationReason = SessionTerminationReason::SourceTimeLimit;
    std::strncpy(in.context.requestedDesktopQuality, "ultra",
                 sizeof(in.context.requestedDesktopQuality) - 1);
    std::strncpy(in.context.effectiveDesktopQuality, "standard",
                 sizeof(in.context.effectiveDesktopQuality) - 1);
    std::strncpy(in.context.meshAmbientProbe, "env",
                 sizeof(in.context.meshAmbientProbe) - 1);
    std::strncpy(in.context.sceneRoomAsset, "adopted", sizeof(in.context.sceneRoomAsset) - 1);
    std::strncpy(in.context.sceneSaberAsset, "procedural-fallback",
                 sizeof(in.context.sceneSaberAsset) - 1);
    std::strncpy(in.context.sceneRoomSurfaceDetail, "material-factors",
                 sizeof(in.context.sceneRoomSurfaceDetail) - 1);
    std::snprintf(in.context.sceneRoomSourcePathFingerprint,
                  sizeof(in.context.sceneRoomSourcePathFingerprint), "%s",
                  "0123456789abcdef");
    std::snprintf(in.context.sceneSaberSourcePathFingerprint,
                  sizeof(in.context.sceneSaberSourcePathFingerprint), "%s",
                  "fedcba9876543210");
    std::strncpy(in.context.sceneRoomAssetFailureCode, "none",
                 sizeof(in.context.sceneRoomAssetFailureCode) - 1);
    std::strncpy(in.context.sceneSaberAssetFailureCode, "runtime-fallback",
                 sizeof(in.context.sceneSaberAssetFailureCode) - 1);
    in.sessionDir      = sessionDir;
    in.completedSessionSteps = 42;
    in.durationSeconds = 7.5;
    return in;
}

bool checkSessionDirSidecarsAndStamping(const std::string& dir) {
    const SessionOutcomeResult r = writeSessionOutcome(makeInput(dir));
    if (!r.allWritesSucceeded) return fail("writes failed in session-dir mode");
    if (!r.writes.combat || !r.writes.movement || !r.writes.achievements || !r.writes.context ||
        !r.writes.manifest || !r.writes.career || r.writes.allSkippedForReplay) {
        return fail("successful session outcome did not expose every sidecar write");
    }

    for (const char* name : {"combat_last.json", "movement_last.json",
                             "achievements_last.json", "context_last.json", "outcome_last.json",
                             "career.json"}) {
        if (!std::filesystem::exists(dir + "/" + name)) {
            std::fprintf(stderr, "FAIL: missing sidecar %s\n", name);
            return false;
        }
    }

    // Stamping happens inside writeSessionOutcome (the input summaries carry
    // zeros): the written documents must show the loop's truth, not the
    // gameplay system's.
    const std::string combatJson = slurp(dir + "/combat_last.json");
    if (combatJson.find("\"frames\": 42") == std::string::npos) {
        return fail("combat sidecar missing the stamped frame count");
    }
    if (combatJson.find("\"durationSeconds\": 7.500") == std::string::npos) {
        return fail("combat sidecar missing the stamped duration");
    }
    const std::string movementJson = slurp(dir + "/movement_last.json");
    if (movementJson.find("\"frames\": 42") == std::string::npos) {
        return fail("movement sidecar missing the stamped frame count");
    }
    const std::string contextJson = slurp(dir + "/context_last.json");
    if (contextJson.find("\"schema\": \"mdojoxr.sessionRunContext.v28\"") ==
            std::string::npos ||
        contextJson.find("\"selectedMode\": \"wellness\"") == std::string::npos ||
        contextJson.find("\"objective\": \"cycles\"") == std::string::npos ||
        contextJson.find("\"objectiveGoal\": 3") == std::string::npos ||
        contextJson.find("\"campaignStartLevel\": \"none\"") == std::string::npos ||
        contextJson.find("\"carriedFocus\": \"smoothness\"") == std::string::npos ||
        contextJson.find("\"focusWarmUp\": false") == std::string::npos ||
        contextJson.find("\"tuningReachEmphasis\": 0.25") == std::string::npos ||
        contextJson.find("\"tuningSymmetryEmphasis\": 0.5") == std::string::npos ||
        contextJson.find("\"tuningSmoothnessEmphasis\": 0.75") == std::string::npos ||
        contextJson.find("\"sourceTimeLimitSeconds\": 90") == std::string::npos ||
        contextJson.find("\"mockControllerDropout\": true") == std::string::npos ||
        contextJson.find("\"mockHeadsetDropout\": true") == std::string::npos ||
        contextJson.find("\"recordingPolicy\": \"best-effort\"") == std::string::npos ||
        contextJson.find("\"recordingState\": \"completed\"") == std::string::npos ||
        contextJson.find("\"recordedTrackingFrames\": 0") == std::string::npos ||
        contextJson.find("\"completedSessionSteps\": 42") == std::string::npos ||
        contextJson.find("\"trackingSourceTransitions\": 0") == std::string::npos ||
        contextJson.find("\"trackingSourceMixed\": false") == std::string::npos ||
        contextJson.find("\"careerSourceEligibility\": \"eligible\"") == std::string::npos ||
        contextJson.find("\"sourceElapsedSeconds\": 7.5") == std::string::npos ||
        contextJson.find("\"rulesElapsedSeconds\": 3") == std::string::npos ||
        contextJson.find("\"skippedSourceSeconds\": 4.5") == std::string::npos ||
        contextJson.find("\"presentationSubmittedFrames\": 12") == std::string::npos ||
        contextJson.find("\"presentationConfirmedFrames\": 10") == std::string::npos ||
        contextJson.find("\"presentationSubmittedRecreatedFrames\": 2") ==
            std::string::npos ||
        contextJson.find("\"presentationSkippedZeroExtentFrames\": 3") ==
            std::string::npos ||
        contextJson.find("\"presentationSkippedSwapchainRecreatedFrames\": 4") ==
            std::string::npos ||
        contextJson.find("\"presentationSkippedRenderTargetRebuildFrames\": 5") ==
            std::string::npos ||
        contextJson.find("\"presentationRetirementStatus\": \"completed\"") ==
            std::string::npos ||
        contextJson.find("\"presentationRetirementResult\": 0") ==
            std::string::npos ||
        contextJson.find("\"screenshotEvidenceStatus\": \"target-frame-skipped\"") ==
            std::string::npos ||
        contextJson.find("\"screenshotEvidenceDetail\": \"target-frame-not-submitted\"") ==
            std::string::npos ||
        contextJson.find("\"terminationReason\": \"source-time-limit\"") ==
            std::string::npos ||
        contextJson.find("\"requestedDesktopQuality\": \"ultra\"") == std::string::npos ||
        contextJson.find("\"effectiveDesktopQuality\": \"standard\"") == std::string::npos ||
        contextJson.find("\"meshAmbientProbe\": \"env\"") == std::string::npos ||
        contextJson.find("\"sceneRoomAsset\": \"adopted\"") == std::string::npos ||
        contextJson.find("\"sceneSaberAsset\": \"procedural-fallback\"") ==
            std::string::npos ||
        contextJson.find("\"sceneRoomSurfaceDetail\": \"material-factors\"") ==
            std::string::npos ||
        contextJson.find("\"sceneSaberSurfaceDetail\": \"not-available\"") ==
            std::string::npos ||
        contextJson.find("\"sceneRoomSourcePathFingerprint\": \"0123456789abcdef\"") ==
            std::string::npos ||
        contextJson.find("\"sceneSaberSourcePathFingerprint\": \"fedcba9876543210\"") ==
            std::string::npos ||
        contextJson.find("\"sceneRoomAssetFailureCode\": \"none\"") ==
            std::string::npos ||
        contextJson.find("\"sceneSaberAssetFailureCode\": \"runtime-fallback\"") ==
            std::string::npos) {
        return fail("context sidecar missing selected session policy");
    }

    if (r.career.profile.sessionsPlayed != 1) return fail("first run should be session #1");
    if (!r.career.newBestCombo) return fail("first combo should be a career best");
    return true;
}

bool checkCareerAccumulatesAcrossRuns(const std::string& dir) {
    // Second run, lower combo: sessions advance, best combo stays.
    SessionOutcomeInput in = makeInput(dir);
    in.combat.bestCombo = 1;
    const SessionOutcomeResult r = writeSessionOutcome(in);
    if (r.career.profile.sessionsPlayed != 2) return fail("career did not accumulate sessions");
    if (r.career.newBestCombo) return fail("lower combo flagged as career best");
    if (r.career.profile.bestComboEver != 3) return fail("career best combo regressed");
    return true;
}

bool checkCareerFeedbackRequiresPublication(const std::string& root) {
    const std::string dir = root + "/career-publication";
    std::filesystem::create_directories(dir);
    const std::string careerPath = dir + "/career.json";
    CareerProfile seed;
    seed.sessionsPlayed = 7;
    seed.totalPlaySeconds = 52.25;
    seed.totalDeflectionsEver = 11;
    seed.bestComboEver = 2;
    seed.movementDerivationRevision = kMovementDerivationRevision;
    seed.bestReachCoverage01 = 0.25f;
    seed.bestHandSymmetry01 = 0.5f;
    seed.bestFlowSmoothness01 = 0.25f;
    seed.bestSessionStars = 1;
    seed.achievementsEverMask = achievementBit(AchievementId::FirstBlood);
    if (!writeCareerProfile(careerPath, seed)) return fail("could not seed career publication fixture");
    const std::string careerBefore = slurp(careerPath);
    const CareerProfile prior = loadCareerProfile(careerPath);
    if (careerBefore.empty() || careerProfileJson(prior) != careerProfileJson(seed)) {
        return fail("career publication fixture did not round-trip its prior profile");
    }

    SessionOutcomeInput in = makeInput(dir);
    in.recordingPath = dir + "/session.mdojoxr";
    in.recordingSessionId = 9001;
    in.recordedTrackingFrames = in.completedSessionSteps;
    in.combat.bestCombo = kComboMasterThreshold + 2;
    in.combat.deflections = in.combat.bestCombo + 1;
    in.combat.durationSeconds = in.durationSeconds;
    in.movement.durationSeconds = in.durationSeconds;
    in.achievements = evaluateAchievements(in.combat, in.movement);
    const CareerMergeResult candidate =
        mergeSessionIntoCareer(prior, in.combat, in.movement, in.achievements);
    if (!candidate.newBestCombo || !candidate.newBestGrade || candidate.firstUnlockedMask == 0 ||
        candidate.profile.sessionsPlayed != prior.sessionsPlayed + 1) {
        return fail("career publication fixture did not propose new progression and awards");
    }

    // This boundary accepts an already-finalized recording identity; an opaque
    // sentinel checks raw-file preservation without claiming reader-valid bytes.
    const std::string rawBefore = "raw evidence preservation sentinel\n";
    {
        std::ofstream raw(in.recordingPath, std::ios::binary);
        raw << rawBefore;
        raw.close();
        if (!raw) return fail("could not seed raw preservation sentinel");
    }
    // A nonempty directory survives SidecarFile's remove and prevents only the
    // career temporary-file open, independently of permissions or process user.
    const std::string blocker = careerPath + ".tmp";
    std::filesystem::create_directory(blocker);
    {
        std::ofstream marker(blocker + "/keep");
        marker << "career-only publication blocker\n";
        marker.close();
        if (!marker) return fail("could not make career publication blocker nonempty");
    }
    const SessionOutcomeResult failed = writeSessionOutcome(in);
    if (!failed.writes.combat || !failed.writes.movement || !failed.writes.achievements ||
        !failed.writes.context || !failed.writes.manifest || failed.writes.career ||
        failed.writes.careerSkippedForIncompleteRun || failed.writes.careerSkippedForMixedTrackingSource ||
        failed.writes.careerSkippedForResearchExercise || failed.writes.careerSkippedForUncommittedOutcome ||
        failed.writes.allSkippedForReplay || failed.allWritesSucceeded ||
        sessionOutcomeExitCode(failed) == 0 || !std::filesystem::is_directory(blocker)) {
        return fail("career-only failure did not retain the core commit and report failed publication");
    }
    if (slurp(careerPath) != careerBefore || slurp(in.recordingPath) != rawBefore ||
        careerProfileJson(failed.career.profile) != careerProfileJson(prior) ||
        failed.career.newBestCombo || failed.career.newBestGrade || failed.career.firstUnlockedMask != 0) {
        return fail("failed career publication exposed provisional progression or changed prior evidence");
    }
    const std::array<const char*, 5> suffixes{
        ".combat.json", ".movement.json", ".achievements.json", ".context.json", ".outcome.json"};
    std::array<std::string, 5> committed;
    for (std::size_t i = 0; i < suffixes.size(); ++i) {
        committed[i] = slurp(in.recordingPath + suffixes[i]);
        if (committed[i].empty()) return fail("career-only failure lost a committed session artifact");
    }

    std::filesystem::remove_all(blocker);
    const SessionOutcomeResult saved = writeSessionOutcome(in);
    if (!saved.allWritesSucceeded || !saved.writes.perRecordingArtifactsSucceeded() ||
        !saved.writes.manifest || !saved.writes.career || sessionOutcomeExitCode(saved) != 0 ||
        careerProfileJson(saved.career.profile) != careerProfileJson(candidate.profile) ||
        slurp(careerPath) != careerProfileJson(candidate.profile) ||
        saved.career.newBestCombo != candidate.newBestCombo ||
        saved.career.newBestGrade != candidate.newBestGrade ||
        saved.career.firstUnlockedMask != candidate.firstUnlockedMask ||
        slurp(in.recordingPath) != rawBefore || std::filesystem::exists(blocker)) {
        return fail("healthy career publication did not return and persist exactly one proposed merge");
    }
    for (std::size_t i = 0; i < suffixes.size(); ++i) {
        if (slurp(in.recordingPath + suffixes[i]) != committed[i]) {
            return fail("career publication outcome changed the committed session artifacts");
        }
    }
    return true;
}

bool checkRecordingPathPlacesSidecarsBesideIt(const std::string& dir) {
    const std::string rec = dir + "/rec/session.mdojoxr";
    const std::string screenshot = dir + "/rec/preview.ppm";
    std::filesystem::create_directories(std::filesystem::path(screenshot).parent_path());
    {
        std::ofstream image(screenshot, std::ios::binary);
        image << "P6\n1 1\n255\n\x10\x20\x30";
    }
    PresentationEvidence presentation;
    if (!describePublishedPresentationImage(screenshot, 7, presentation)) {
        return fail("could not fingerprint published screenshot fixture");
    }
    bindPresentationCaptureStamp(presentation, {
        .graphicsProfile = GraphicsProfile::Desktop,
        .graphicsDetail = GraphicsDetail::High,
        .qualityGeneration = 4,
        .stylePublicationSha256 = std::string(64, 'c'),
        .publishedStyleCount = 3,
        .verifiedStyleTextureCacheBytes = 8192,
        .refractionEnabled = true,
        .transmissiveCrystalCount = 4,
        .hexGlow = true,
        .ledBars = true,
        .starfield = true,
        .animatedDojo = true,
        .starCount = 1500,
        .nebulaCount = 5,
    });
    {
        const std::string notAnImage = dir + "/rec/not-an-image.bin";
        std::ofstream invalid(notAnImage, std::ios::binary);
        invalid << "not an image";
        invalid.close();
        PresentationEvidence rejected;
        if (describePublishedPresentationImage(notAnImage, 7, rejected)) {
            return fail("non-PPM presentation evidence was accepted");
        }
    }
    SessionOutcomeInput in = makeInput(dir);
    std::strncpy(in.context.sceneRoomAsset, "gpu-adoption-fallback",
                 sizeof(in.context.sceneRoomAsset) - 1);
    in.recordingPath = rec;
    in.recordingSessionId = 123456789ULL;
    in.recordedTrackingFrames = 42;
    in.presentationEvidence = presentation;
    const SessionOutcomeResult r = writeSessionOutcome(in);
    if (!r.allWritesSucceeded) return fail("writes failed in recording mode");

    for (const char* suffix : {".combat.json", ".movement.json", ".achievements.json",
                               ".context.json", ".outcome.json", ".presentation.json"}) {
        if (!std::filesystem::exists(rec + suffix)) {
            std::fprintf(stderr, "FAIL: missing recording sidecar *%s\n", suffix);
            return false;
        }
    }
    const std::string manifest = slurp(rec + ".outcome.json");
    if (manifest.find("\"schema\": \"mdojoxr.sessionOutcome.v24\"") == std::string::npos ||
        manifest.find("\"recordingSessionId\": 123456789") == std::string::npos ||
        manifest.find("\"frames\": 42") == std::string::npos ||
        manifest.find("\"combat\": \"mdojoxr.combatSummary.v9\"") == std::string::npos ||
        manifest.find("\"movement\": \"mdojoxr.movementSummary.v3\"") == std::string::npos ||
        manifest.find("\"context\": \"mdojoxr.sessionRunContext.v28\"") == std::string::npos) {
        return fail("recording outcome manifest did not commit the complete artifact set");
    }
    if (slurp(rec + ".context.json").find(
            "\"sceneRoomAsset\": \"gpu-adoption-fallback\"") == std::string::npos) {
        return fail("recording context truncated or lost GPU adoption provenance");
    }
    if (slurp(rec + ".context.json").find("\"recordedTrackingFrames\": 42") ==
            std::string::npos ||
        slurp(rec + ".context.json").find("\"completedSessionSteps\": 42") ==
            std::string::npos) {
        return fail("recording context lost frame-count provenance");
    }
    const std::string presentationJson = slurp(rec + ".presentation.json");
    if (!r.writes.presentationEvidence ||
        presentationJson.find("\"schema\": \"mdojoxr.presentationEvidence.v6\"") == std::string::npos ||
        presentationJson.find("\"recordingSessionId\": 123456789") == std::string::npos ||
        presentationJson.find("\"frames\": 42") == std::string::npos ||
        presentationJson.find("\"requestedFrame\": 7") == std::string::npos ||
        presentationJson.find("\"effectiveGraphicsProfile\": \"desktop\"") == std::string::npos ||
        presentationJson.find("\"effectiveGraphicsDetail\": \"high\"") == std::string::npos ||
        presentationJson.find("\"qualityGeneration\": 4") == std::string::npos ||
        presentationJson.find("\"publishedStyleCount\": 3") == std::string::npos ||
        presentationJson.find("\"refractionEnabled\": true") == std::string::npos ||
        presentationJson.find("\"transmissiveCrystalCount\": 4") == std::string::npos ||
        presentationJson.find("\"imageFormat\": \"ppm-p6\"") == std::string::npos ||
        presentationJson.find("\"imageWidth\": 1") == std::string::npos ||
        presentationJson.find("\"imageHeight\": 1") == std::string::npos ||
        presentationJson.find("\"nonBlackPixelCount\": 1") == std::string::npos ||
        presentationJson.find("\"maxChannelValue\": 48") == std::string::npos ||
        presentationJson.find("\"imageBytes\": 14") == std::string::npos ||
        presentationJson.find("\"imageFnv1a64\": \"") == std::string::npos) {
        return fail("recording presentation evidence lost its bound screenshot identity");
    }
    for (const char* suffix : {".combat.json", ".movement.json", ".achievements.json",
                               ".context.json", ".outcome.json"}) {
        if (slurp(rec + suffix).find("\"recordingSessionId\": 123456789") ==
            std::string::npos) {
            return fail("recording sidecar missing finalized binary session identity");
        }
    }
    // Career stays keyed to the session dir regardless of recording: it is a
    // cross-run aggregate, not a per-recording artifact.
    if (r.career.profile.sessionsPlayed != 3) return fail("career ignored the recorded run");
    return true;
}

bool checkReplayRunLeavesCareerUntouched(const std::string& dir) {
    // Replay is read-only truth: even a career-beating combo must not rewrite
    // rolling sidecars or career.json. The prior profile is still returned so
    // the exit summary can report real career state.
    const std::string careerPath = dir + "/career.json";
    const std::string before = slurp(careerPath);
    const std::string combatBefore = slurp(dir + "/combat_last.json");
    const std::string movementBefore = slurp(dir + "/movement_last.json");
    const std::string achievementsBefore = slurp(dir + "/achievements_last.json");
    const std::string contextBefore = slurp(dir + "/context_last.json");
    const std::string manifestBefore = slurp(dir + "/outcome_last.json");
    if (before.empty()) return fail("career fixture missing before replay check");
    const CareerProfile prior = loadCareerProfile(careerPath);

    SessionOutcomeInput in = makeInput(dir);
    in.context.interpretationKind = SessionInterpretationKind::CurrentRuntimeReinterpretation;
    in.context.replayIdentity = ReplayRecordingIdentity{123456789ULL, 2u, 160u};
    in.combat.bestCombo = 99;  // would be a new career best if merged
    const SessionOutcomeResult r = writeSessionOutcome(in);

    if (slurp(careerPath) != before) return fail("replay run rewrote career.json");
    if (slurp(dir + "/combat_last.json") != combatBefore ||
        slurp(dir + "/movement_last.json") != movementBefore ||
        slurp(dir + "/achievements_last.json") != achievementsBefore ||
        slurp(dir + "/context_last.json") != contextBefore ||
        slurp(dir + "/outcome_last.json") != manifestBefore) {
        return fail("replay run rewrote live session sidecars");
    }
    if (!r.allWritesSucceeded || r.writes.combat || r.writes.movement ||
        r.writes.achievements || r.writes.context || r.writes.manifest || r.writes.career ||
        !r.writes.allSkippedForReplay) {
        return fail("replay outcome did not expose its read-only sidecar policy");
    }
    if (r.career.newBestCombo) return fail("replay run flagged a career best");
    if (r.career.profile.sessionsPlayed != 3) {
        return fail("replay run did not return the prior career profile");
    }
    if (r.career.profile.bestComboEver != 3) {
        return fail("replay run distorted the returned career best");
    }
    if (r.career.profile.bestSessionStars != prior.bestSessionStars ||
        r.career.profile.totalHoldsCompleted != prior.totalHoldsCompleted ||
        r.career.profile.lastFocus != prior.lastFocus ||
        r.career.profile.bestReachCoverage01 != prior.bestReachCoverage01 ||
        r.career.profile.bestHandSymmetry01 != prior.bestHandSymmetry01 ||
        r.career.profile.bestFlowSmoothness01 != prior.bestFlowSmoothness01) {
        return fail("replay run distorted returned progression state");
    }
    return true;
}

bool checkIncompleteRunPreservesCareer(const std::string& dir) {
    // A host failure can still yield valid per-run evidence, but the partial
    // run must not advance cross-session progression or alter its JSON file.
    const std::string careerPath = dir + "/career.json";
    const std::string before = slurp(careerPath);
    const CareerProfile prior = loadCareerProfile(careerPath);
    if (before.empty()) return fail("career fixture missing before incomplete-run check");

    SessionOutcomeInput in = makeInput(dir);
    in.recordingPath = dir + "/incomplete/session.mdojoxr";
    in.recordingSessionId = 777;
    in.recordedTrackingFrames = 42;
    in.incompleteRun = true;
    in.combat.bestCombo = 99;  // must not become a career best
    in.context.terminationReason = SessionTerminationReason::HostFailure;
    const SessionOutcomeResult r = writeSessionOutcome(in);

    if (!r.allWritesSucceeded || !r.writes.combat || !r.writes.movement ||
        !r.writes.achievements || !r.writes.context || !r.writes.manifest ||
        r.writes.career || !r.writes.careerSkippedForIncompleteRun ||
        r.writes.allSkippedForReplay) {
        return fail("incomplete run did not expose its evidence/progression policy");
    }
    if (slurp(careerPath) != before || r.career.profile.sessionsPlayed != prior.sessionsPlayed ||
        r.career.profile.bestComboEver != prior.bestComboEver || r.career.newBestCombo) {
        return fail("incomplete run altered career progression");
    }
    const std::string context = slurp(in.recordingPath + ".context.json");
    if (context.find("\"terminationReason\": \"host-failure\"") == std::string::npos ||
        context.find("\"recordingSessionId\": 777") == std::string::npos) {
        return fail("incomplete run context did not preserve host-failure provenance");
    }
    return true;
}

bool checkMixedSourceRunPreservesCareer(const std::string& dir) {
    // Mixed-source raw capture and its sidecars remain useful evidence, but
    // their combined movement metrics cannot become cross-session training
    // truth. This is distinct from an incomplete run: the artifact set may be
    // complete and reviewable while the career is deliberately unchanged.
    const std::string careerPath = dir + "/career.json";
    const std::string before = slurp(careerPath);
    const CareerProfile prior = loadCareerProfile(careerPath);

    SessionOutcomeInput in = makeInput(dir);
    in.recordingPath = dir + "/mixed-source/session.mdojoxr";
    in.recordingSessionId = 778;
    in.recordedTrackingFrames = 42;
    in.context.trackingSourceTransitions = 1;
    in.context.trackingSourceMixed = true;
    std::strncpy(in.context.careerSourceEligibility, "mixed-source",
                 sizeof(in.context.careerSourceEligibility) - 1);
    in.combat.bestCombo = 99;
    const SessionOutcomeResult r = writeSessionOutcome(in);

    if (!r.allWritesSucceeded || !r.writes.combat || !r.writes.movement ||
        !r.writes.achievements || !r.writes.context || !r.writes.manifest ||
        r.writes.career || !r.writes.careerSkippedForMixedTrackingSource ||
        r.writes.careerSkippedForIncompleteRun) {
        return fail("mixed-source run did not expose review-only career policy");
    }
    if (slurp(careerPath) != before || r.career.profile.sessionsPlayed != prior.sessionsPlayed ||
        r.career.profile.bestComboEver != prior.bestComboEver || r.career.newBestCombo) {
        return fail("mixed-source run altered career progression");
    }
    return true;
}

bool checkFrameCountMismatchLeavesEvidenceUncommitted(const std::string& dir) {
    // A raw capture can be recorded immediately before a host failure stops
    // the ordered domain step. Preserve both truths, but never manufacture a
    // manifest claiming the completed-step summaries describe all raw frames.
    const std::string recording = dir + "/frame-count-mismatch/session.mdojoxr";
    const std::string careerPath = dir + "/career.json";
    const std::string careerBefore = slurp(careerPath);
    const CareerProfile prior = loadCareerProfile(careerPath);

    SessionOutcomeInput in = makeInput(dir);
    in.recordingPath = recording;
    in.recordingSessionId = 991;
    in.recordedTrackingFrames = 43;
    in.incompleteRun = true;
    in.context.terminationReason = SessionTerminationReason::HostFailure;
    const SessionOutcomeResult r = writeSessionOutcome(in);

    if (r.allWritesSucceeded || !r.writes.combat || !r.writes.movement ||
        !r.writes.achievements || !r.writes.context || r.writes.manifest ||
        !r.writes.manifestSkippedForFrameCountMismatch || r.writes.career ||
        !r.writes.careerSkippedForIncompleteRun) {
        return fail("frame-count mismatch published a coherent outcome");
    }
    if (std::filesystem::exists(recording + ".outcome.json")) {
        return fail("frame-count mismatch wrote an outcome manifest");
    }
    if (slurp(recording + ".combat.json").find("\"frames\": 42") == std::string::npos ||
        slurp(recording + ".movement.json").find("\"frames\": 42") == std::string::npos) {
        return fail("frame-count mismatch rewrote completed domain steps");
    }
    const std::string context = slurp(recording + ".context.json");
    if (context.find("\"recordedTrackingFrames\": 43") == std::string::npos ||
        context.find("\"completedSessionSteps\": 42") == std::string::npos) {
        return fail("frame-count mismatch lost divergent provenance");
    }
    if (slurp(careerPath) != careerBefore || r.career.profile.sessionsPlayed != prior.sessionsPlayed) {
        return fail("frame-count mismatch advanced career progression");
    }
    return true;
}

bool checkWriteFailureMapsToNonzeroExit(const std::string& dir) {
    // A regular file cannot serve as the session directory. This is a
    // deterministic, permission-independent way to make every sidecar write
    // fail while still exercising SessionOutcome's best-effort policy.
    const std::string blocked = dir + "/blocked-session-dir";
    {
        std::ofstream marker(blocked);
        if (!marker) return fail("could not create blocked session-dir marker");
        marker << "not a directory\n";
    }

    SessionOutcomeInput in = makeInput(blocked);
    const SessionOutcomeResult r = writeSessionOutcome(in);
    if (r.allWritesSucceeded) return fail("blocked session directory reported successful writes");
    if (r.writes.combat || r.writes.movement || r.writes.achievements ||
        r.writes.context || r.writes.manifest || r.writes.career) {
        return fail("blocked session directory hid failed sidecar writes");
    }
    if (sessionOutcomeExitCode(r) == 0) {
        return fail("failed outcome mapped to a successful app exit");
    }
    return true;
}

bool checkSidecarFailureContainment(const std::string& dir) {
    const std::string blocked = dir + "/callback-blocker";
    { std::ofstream marker(blocked); marker << "not a directory"; }
    int calls = 0;
    if (writeSessionSidecar(blocked + "/artifact.json", "contract", [&](const auto&) {
            ++calls; return true;
        }) || calls != 0) return fail("directory error reached the writer callback");

    const std::string path = dir + "/exception-isolation.json";
    if (!writeSidecarText(path, "previous document")) return fail("could not seed atomic document");
    for (const bool standard : {true, false}) {
        calls = 0;
        if (writeSessionSidecar(path, "contract", [&](const auto&) -> bool {
                ++calls;
                if (standard) throw std::runtime_error("injected encoder failure");
                throw 7;
            }) || calls != 1 || slurp(path) != "previous document") {
            return fail("writer exception escaped, retried or damaged prior publication");
        }
    }
    if (!writeSessionSidecar(path, "contract", [&](const auto& target) {
            return writeSidecarText(target, "next document");
        }) || slurp(path) != "next document") return fail("later independent write was lost");

    const auto previousDirectory = std::filesystem::current_path();
    std::filesystem::current_path(dir);
    const bool bareFilenameWritten = writeSessionSidecar("bare.json", "contract", [](const auto& target) {
        return writeSidecarText(target, "bare filename");
    });
    std::filesystem::current_path(previousDirectory);
    return bareFilenameWritten || fail("bare filename treated as an empty directory request");
}

bool checkReusedReceiptCannotCommitPartialReplacement(const std::string& root) {
    for (const bool recordingBacked : {false, true}) {
        const std::string dir = root + (recordingBacked ? "/reused-recording" : "/reused-rolling");
        SessionOutcomeInput in = makeInput(dir);
        if (recordingBacked) {
            in.recordingPath = dir + "/same.mdojoxr";
            in.recordingSessionId = 777;
            in.recordedTrackingFrames = in.completedSessionSteps;
        }
        const auto prior = writeSessionOutcome(in);
        const std::string receipt = sessionSidecarPath(in.recordingPath, dir,
                                                      "outcome_last.json", ".outcome.json");
        if (!prior.writes.manifest || !std::filesystem::exists(receipt)) {
            return fail("could not seed reused committed outcome");
        }
        const std::string careerBefore = slurp(dir + "/career.json");
        in.combat.deflections = 99;
        in.context.gameplayDerivationRevision = 0;  // fail context after earlier writes succeed
        const auto failed = writeSessionOutcome(in);
        if (failed.allWritesSucceeded || failed.writes.context || failed.writes.manifest ||
            !failed.writes.combat || !failed.writes.movement || !failed.writes.achievements ||
            failed.writes.career || slurp(dir + "/career.json") != careerBefore) {
            return fail("partial replacement broke fan-out or progression policy");
        }
        if (std::filesystem::exists(receipt)) {
            return fail("previous receipt survived a partial replacement of its artifact set");
        }
        // A malformed receipt destination must fail closed before changing
        // any member. Even an empty directory must not be deleted as a file.
        std::filesystem::create_directory(receipt);
        const std::string combatPath = sessionSidecarPath(in.recordingPath, dir,
                                                         "combat_last.json", ".combat.json");
        const std::string combatBefore = slurp(combatPath);
        in.context.gameplayDerivationRevision = kGameplayDerivationRevision;
        in.combat.deflections = 100;
        const auto blocked = writeSessionOutcome(in);
        if (!blocked.writes.manifestInvalidationFailed || blocked.allWritesSucceeded ||
            blocked.writes.combat || blocked.writes.context || blocked.writes.career ||
            !blocked.writes.careerSkippedForUncommittedOutcome ||
            slurp(combatPath) != combatBefore || slurp(dir + "/career.json") != careerBefore ||
            !std::filesystem::is_directory(receipt)) {
            return fail("blocked receipt invalidation modified the previous artifact set");
        }
    }
    return true;
}

bool checkUncommittedRunPreservesCareer(const std::string& dir) {
    // A failed per-recording fan-out may retain some local evidence, but it
    // must not advance the aggregate without the final outcome receipt.
    const std::string careerPath = dir + "/career.json";
    const std::string before = slurp(careerPath);
    const CareerProfile prior = loadCareerProfile(careerPath);
    const std::string blockedParent = dir + "/blocked-recording-parent";
    {
        std::ofstream marker(blockedParent);
        if (!marker) return fail("could not create blocked recording parent marker");
    }

    SessionOutcomeInput in = makeInput(dir);
    in.recordingPath = blockedParent + "/session.mdojoxr";
    in.recordingSessionId = 888;
    in.recordedTrackingFrames = 42;
    in.combat.bestCombo = 99;
    const SessionOutcomeResult r = writeSessionOutcome(in);

    if (r.writes.manifest || r.writes.career ||
        !r.writes.careerSkippedForUncommittedOutcome ||
        r.writes.careerSkippedForIncompleteRun) {
        return fail("uncommitted run did not expose its progression policy");
    }
    if (slurp(careerPath) != before ||
        r.career.profile.sessionsPlayed != prior.sessionsPlayed ||
        r.career.profile.bestComboEver != prior.bestComboEver || r.career.newBestCombo) {
        return fail("uncommitted run altered career progression");
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: session_outcome_contract <scratch-session-dir>\n");
        return 1;
    }
    const std::string dir = argv[1];
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    if (!checkTerminationReasonLabels()) return 1;
    if (!checkLongestAssetProvenanceFitsContext()) return 1;
    if (!checkSessionDirSidecarsAndStamping(dir)) return 1;
    if (!checkCareerAccumulatesAcrossRuns(dir)) return 1;
    if (!checkCareerFeedbackRequiresPublication(dir)) return 1;
    if (!checkRecordingPathPlacesSidecarsBesideIt(dir)) return 1;
    if (!checkIncompleteRunPreservesCareer(dir)) return 1;
    if (!checkMixedSourceRunPreservesCareer(dir)) return 1;
    if (!checkFrameCountMismatchLeavesEvidenceUncommitted(dir)) return 1;
    if (!checkReplayRunLeavesCareerUntouched(dir)) return 1;
    if (!checkUncommittedRunPreservesCareer(dir)) return 1;
    if (!checkWriteFailureMapsToNonzeroExit(dir)) return 1;
    if (!checkSidecarFailureContainment(dir)) return 1;
    if (!checkReusedReceiptCannotCommitPartialReplacement(dir)) return 1;
    std::printf("session outcome contract ok\n");
    return 0;
}
