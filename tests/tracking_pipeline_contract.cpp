#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>

#include "app/RecordingAdmission.h"
#include "app/QuestRunReport.h"
#include "app/TrackingPipelineConfigResolver.h"
#include "persistence/BinarySessionReader.h"
#include "gameplay/SimpleDojoMode.h"
#include "session/TrackingSourceContinuity.h"
#include "tracking/TrackingFrameValidation.h"
#include "tracking/TrackingPipeline.h"
#include "support/ReplayClockFixtures.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

const mdojo::TrackingPipeline::TrackingSample* sampleOrFail(
    const mdojo::TrackingPipeline::CaptureResult& result, const char* message) {
    const auto* sample = std::get_if<mdojo::TrackingPipeline::TrackingSample>(&result);
    if (!sample) fail(message);
    return sample;
}

const mdojo::TrackingPipeline::TrackingFailure* failureOrFail(
    const mdojo::TrackingPipeline::CaptureResult& result, const char* message) {
    const auto* failure = std::get_if<mdojo::TrackingPipeline::TrackingFailure>(&result);
    if (!failure) fail(message);
    return failure;
}

bool checkStartupSource(const mdojo::TrackingPipeline& pipeline,
                        mdojo::TrackingStartupSource expected,
                        const char* expectedName) {
    const mdojo::TrackingStartupSource actual = pipeline.startupSource();
    if (actual != expected) return fail("pipeline startup source mismatch");
    if (std::strcmp(mdojo::trackingStartupSourceName(actual), expectedName) != 0) {
        return fail("pipeline startup source display name mismatch");
    }
    return true;
}

bool checkStartupSourcePrecedence() {
    struct SourceCase {
        mdojo::TrackingStartupState state;
        mdojo::TrackingStartupSource expected;
        const char* expectedName;
    };
    // Each row is a resolved runtime state. Replay wins over every other
    // source, then live XR, then desktop, then the selected mock profile.
    const SourceCase cases[] = {
        {{false, false, false, false}, mdojo::TrackingStartupSource::MockSaber,
         "mock-saber"},
        {{false, false, false, true}, mdojo::TrackingStartupSource::MockGuard,
         "mock-guard"},
        {{false, false, true, false}, mdojo::TrackingStartupSource::Desktop,
         "desktop"},
        {{false, false, true, true}, mdojo::TrackingStartupSource::Desktop,
         "desktop"},
        {{false, true, false, false},
         mdojo::TrackingStartupSource::LiveXrWithMockSaberFallback,
         "live-xr-primary/mock-saber-fallback"},
        {{false, true, false, true},
         mdojo::TrackingStartupSource::LiveXrWithMockGuardFallback,
         "live-xr-primary/mock-guard-fallback"},
        {{false, true, true, false},
         mdojo::TrackingStartupSource::LiveXrWithDesktopFallback,
         "live-xr-primary/desktop-fallback"},
        {{false, true, true, true},
         mdojo::TrackingStartupSource::LiveXrWithDesktopFallback,
         "live-xr-primary/desktop-fallback"},
        {{true, false, false, false}, mdojo::TrackingStartupSource::Replay,
         "replay"},
        {{true, false, false, true}, mdojo::TrackingStartupSource::Replay,
         "replay"},
        {{true, false, true, false}, mdojo::TrackingStartupSource::Replay,
         "replay"},
        {{true, false, true, true}, mdojo::TrackingStartupSource::Replay,
         "replay"},
        {{true, true, false, false}, mdojo::TrackingStartupSource::Replay,
         "replay"},
        {{true, true, false, true}, mdojo::TrackingStartupSource::Replay,
         "replay"},
        {{true, true, true, false}, mdojo::TrackingStartupSource::Replay,
         "replay"},
        {{true, true, true, true}, mdojo::TrackingStartupSource::Replay,
         "replay"},
    };
    for (const SourceCase& sourceCase : cases) {
        const auto actual = mdojo::resolveTrackingStartupSource(sourceCase.state);
        if (actual != sourceCase.expected ||
            std::strcmp(mdojo::trackingStartupSourceName(actual), sourceCase.expectedName) != 0) {
            return fail("tracking startup source precedence mismatch");
        }
    }
    return true;
}

bool checkLiveCaptureSourcePrecedence() {
    struct CaptureSourceCase {
        bool liveXrSampleAvailable;
        bool desktopSourceAvailable;
        bool mockGuardDrill;
        mdojo::TrackingSourceKind expected;
    };
    // This is per-frame precedence, unlike startup provenance: an available
    // live XR sample must survive even when both fallback paths exist. When
    // XR has no sample, desktop wins over the selected deterministic mock.
    const CaptureSourceCase cases[] = {
        {true,  false, false, mdojo::TrackingSourceKind::LiveXR},
        {true,  false, true,  mdojo::TrackingSourceKind::LiveXR},
        {true,  true,  false, mdojo::TrackingSourceKind::LiveXR},
        {true,  true,  true,  mdojo::TrackingSourceKind::LiveXR},
        {false, true,  false, mdojo::TrackingSourceKind::Desktop},
        {false, true,  true,  mdojo::TrackingSourceKind::Desktop},
        {false, false, false, mdojo::TrackingSourceKind::MockSaber},
        {false, false, true,  mdojo::TrackingSourceKind::MockGuardDrill},
    };
    for (const CaptureSourceCase& sourceCase : cases) {
        if (mdojo::resolveLiveCaptureSource(sourceCase.liveXrSampleAvailable,
                                            sourceCase.desktopSourceAvailable,
                                            sourceCase.mockGuardDrill) != sourceCase.expected) {
            return fail("live capture source precedence mismatch");
        }
    }
    return true;
}

bool checkTrackingFrameValidationIssues() {
    mdojo::TrackingFrame valid;
    if (mdojo::trackingFrameValidationIssue(valid, nullptr) !=
        mdojo::TrackingFrameValidationIssue::None) {
        return fail("valid tracking frame did not receive an empty validation issue");
    }

    mdojo::TrackingFrame nonFinite = valid;
    nonFinite.appTimeSeconds = std::numeric_limits<double>::quiet_NaN();
    if (mdojo::trackingFrameValidationIssue(nonFinite, nullptr) !=
        mdojo::TrackingFrameValidationIssue::NonFiniteValue) {
        return fail("non-finite tracking value did not receive its typed validation issue");
    }
    std::string error;
    if (mdojo::validateTrackingFrame(nonFinite, nullptr, 7, error, "source") ||
        error != "non-finite tracking value at source frame 7") {
        return fail("cold-path tracking validation diagnostic drifted from its typed issue");
    }

    mdojo::TrackingFrame unknownSource = valid;
    unknownSource.sourceKind = 255;
    if (mdojo::trackingFrameValidationIssue(unknownSource, nullptr) !=
        mdojo::TrackingFrameValidationIssue::UnknownSourceKind) {
        return fail("unknown source kind did not receive its typed validation issue");
    }

    mdojo::TrackingFrame previous = valid;
    previous.frameIndex = 4;
    previous.appTimeSeconds = 4.0;
    mdojo::TrackingFrame repeatedIndex = valid;
    repeatedIndex.frameIndex = 4;
    repeatedIndex.appTimeSeconds = 5.0;
    if (mdojo::trackingFrameValidationIssue(repeatedIndex, &previous) !=
        mdojo::TrackingFrameValidationIssue::NonMonotonicFrameIndex) {
        return fail("repeated frame index did not receive its typed validation issue");
    }

    mdojo::TrackingFrame backwardTime = valid;
    backwardTime.frameIndex = 5;
    backwardTime.appTimeSeconds = 3.0;
    if (mdojo::trackingFrameValidationIssue(backwardTime, &previous) !=
        mdojo::TrackingFrameValidationIssue::NonMonotonicAppTime) {
        return fail("backward source time did not receive its typed validation issue");
    }
    return true;
}

bool checkSourceContinuity() {
    mdojo::TrackingSourceContinuity continuity;
    mdojo::TrackingFrame frame{};
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    if (continuity.observe(frame) || continuity.observe(frame)) {
        return fail("source continuity treated an initial/stable source as a transition");
    }
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::Desktop);
    if (!continuity.observe(frame) || continuity.observe(frame)) {
        return fail("source continuity did not expose the one-frame transition edge");
    }
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockGuardDrill);
    if (!continuity.observe(frame)) {
        return fail("source continuity did not expose a subsequent transition edge");
    }
    if (continuity.transitions() != 2 || !continuity.mixed()) {
        return fail("source continuity did not count accepted source transitions");
    }
    frame.sourceKind = 255;
    if (continuity.observe(frame) || continuity.transitions() != 2) {
        return fail("source continuity accepted an invalid source kind");
    }
    return true;
}

class BorrowedXRSource final : public mdojo::XRTrackingSource {
public:
    mdojo::OpenXRSampleResult sample(mdojo::XRSample& out) override {
        out = {};
        ++calls;
        if (calls == 1) {
            return {mdojo::OpenXRSampleStatus::TemporarilyUnavailable,
                    mdojo::OpenXRFailureStage::None, 0};
        }
        if (calls == 2) {
            out.sourceTimestampNs = 123456789;
            out.headTracked = true;
            out.leftTracked = true;
            out.rightTracked = true;
            out.head.position[1] = 1.70f;
            out.leftPose.position[0] = -0.25f;
            out.leftPose.position[1] = 1.25f;
            out.leftPose.position[2] = -0.40f;
            out.rightPose.position[0] = 0.30f;
            out.rightPose.position[1] = 1.30f;
            out.rightPose.position[2] = -0.45f;
            out.rightState.trigger = 0.75f;
            out.rightSecondaryAvailable = true;
            return {mdojo::OpenXRSampleStatus::Sampled,
                    mdojo::OpenXRFailureStage::None, 0};
        }
        return {mdojo::OpenXRSampleStatus::SessionEnded,
                mdojo::OpenXRFailureStage::None, 0};
    }

    int calls = 0;
};

bool checkBorrowedXrSourceUsesOneCanonicalPipeline() {
    BorrowedXRSource xr;
    mdojo::TrackingPipelineConfig config;
    config.enableXR = true;
    config.guidedReachCalibration = true;
    config.borrowedXRSource = &xr;
    mdojo::TrackingPipeline pipeline(config);
    if (!pipeline.xrLive() ||
        !checkStartupSource(pipeline,
                            mdojo::TrackingStartupSource::LiveXrWithMockSaberFallback,
                            "live-xr-primary/mock-saber-fallback")) {
        return fail("borrowed XR source was not selected as the live primary source");
    }

    // A graphics/session owner may be alive before an XR frame is sampleable.
    // Temporary unavailability must use the ordinary fallback path without
    // retiring the borrowed source or inventing an XR frame.
    const auto fallbackResult = pipeline.capture(0.0);
    const auto* fallback = sampleOrFail(
        fallbackResult, "temporarily unavailable borrowed XR did not fall back");
    if (!fallback || fallback->live ||
        fallback->frame.sourceKind !=
            static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
        !pipeline.xrLive()) {
        return fail("temporary borrowed-XR unavailability changed source authority");
    }

    const auto liveResult = pipeline.capture(1.0);
    const auto* live = sampleOrFail(liveResult, "borrowed XR sample was not admitted");
    if (!live || !live->live || live->frame.frameIndex != 1 ||
        live->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::LiveXR) ||
        live->frame.sourceTimestampNs != 123456789 ||
        std::fabs(live->frame.rightController.trigger - 0.75f) > 1.0e-5f ||
        pipeline.guidedReachCalibrationState().phase !=
            mdojo::GuidedReachCalibrationPhase::Armed) {
        return fail("borrowed XR facts did not traverse canonical admission unchanged");
    }

    // A clean end retires XR as a source, then the same capture transaction
    // continues through the configured deterministic fallback. Pipeline
    // shutdown must not own any borrowed XR lifecycle operation.
    const auto endedResult = pipeline.capture(2.0);
    const auto* endedFallback = sampleOrFail(
        endedResult, "ended borrowed XR source did not fall back cleanly");
    if (!endedFallback || endedFallback->live || pipeline.xrLive() || xr.calls != 3) {
        return fail("borrowed XR source did not retire at its typed session end");
    }
    if (pipeline.shutdown().status != mdojo::RecordingFinalizationStatus::NotAttempted) {
        return fail("borrowed-XR pipeline invented recording finalization");
    }
    return true;
}

// The host keeps this source alive. Tests can change acquisition facts without
// constructing a native XR session or giving the pipeline lifecycle ownership.
class ControlledXRSource final : public mdojo::XRTrackingSource {
public:
    ControlledXRSource() {
        next.headTracked = next.rightTracked = true;
        next.head.position[1] = next.rightPose.position[1] = 1.6f;
        next.rightPose.position[0] = 0.72f;
        next.rightSecondaryAvailable = true;
    }

    mdojo::OpenXRSampleResult sample(mdojo::XRSample& out) override {
        ++calls;
        out = next;
        return {status, mdojo::OpenXRFailureStage::None, 0};
    }
    std::uint64_t continuityGeneration() const noexcept override {
        ++generationQueries;
        return generation;
    }
    void press(bool pressed) {
        next.rightState.buttons = pressed ? mdojo::ControllerButton::Secondary : 0;
    }

    mdojo::XRSample next;
    mdojo::OpenXRSampleStatus status = mdojo::OpenXRSampleStatus::Sampled;
    std::uint64_t generation = 0;
    mutable int generationQueries = 0;
    int calls = 0;
};

bool sameCalibrationState(const mdojo::GuidedReachCalibrationState& a,
                          const mdojo::GuidedReachCalibrationState& b) {
    // Compare public values, not padding bytes or private state-machine layout.
    return std::tie(a.phase, a.lastOutcome, a.rejection, a.outcomeRevision,
                    a.activeAttempt, a.sampleCount, a.holdSeconds,
                    a.minimumHoldProgress, a.stabilityRangeM, a.candidateReferenceM,
                    a.lastCommittedReferenceM, a.stableSoFar) ==
           std::tie(b.phase, b.lastOutcome, b.rejection, b.outcomeRevision,
                    b.activeAttempt, b.sampleCount, b.holdSeconds,
                    b.minimumHoldProgress, b.stabilityRangeM, b.candidateReferenceM,
                    b.lastCommittedReferenceM, b.stableSoFar);
}

bool sameCalibrationSummary(const mdojo::GuidedReachCalibrationSummary& a,
                            const mdojo::GuidedReachCalibrationSummary& b) {
    return std::tie(a.enabled, a.attempts, a.commits, a.interruptions, a.lastReferenceM) ==
           std::tie(b.enabled, b.attempts, b.commits, b.interruptions, b.lastReferenceM);
}

bool acceptLive(mdojo::TrackingPipeline& pipeline, double time, std::uint64_t index,
                float reference, bool reset = false) {
    const auto result = pipeline.capture(time);
    const auto* sample = sampleOrFail(result, "controlled live sample was not admitted");
    if (!sample) return false;
    if (!sample->live || sample->frame.frameIndex != index ||
        sample->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::LiveXR) ||
        sample->acquisitionContinuityReset != reset ||
        sample->frame.bodyCalibration.source !=
            static_cast<uint8_t>(mdojo::BodyCalibrationSource::UserMeasured) ||
        std::fabs(sample->frame.bodyCalibration.reachReferenceM - reference) > 1.0e-5f) {
        return fail("controlled live admission changed index, continuity or reference");
    }
    return true;
}

bool rejectWithoutCalibrationMutation(mdojo::TrackingPipeline& pipeline, double time) {
    const auto before = pipeline.guidedReachCalibrationState();
    const auto summary = pipeline.guidedReachCalibrationSummary();
    const auto liveFrames = pipeline.liveTrackedFrames();
    const auto result = pipeline.capture(time);
    const auto* failure = failureOrFail(result, "malformed candidate unexpectedly admitted");
    if (!failure || failure->reason !=
            mdojo::TrackingPipeline::CaptureFailureReason::InvalidTrackingSample ||
        failure->validationIssue != mdojo::TrackingFrameValidationIssue::NonFiniteValue ||
        !sameCalibrationState(before, pipeline.guidedReachCalibrationState()) ||
        !sameCalibrationSummary(summary, pipeline.guidedReachCalibrationSummary()) ||
        pipeline.liveTrackedFrames() != liveFrames) {
        return fail("rejected candidate published calibration or live-frame facts");
    }
    return true;
}

std::string recordingBytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool checkPlaybackFailureStaysExclusive(const std::filesystem::path& outDir) {
    for (const auto& fixture : replay_clock_fixture::cases()) {
        const auto directory = outDir / "playback-failure" / fixture.name;
        const std::string path = replay_clock_fixture::write(directory, fixture.sourceTimes);
        if (path.empty()) return fail("could not write playback-failure fixture");
        const std::string original = recordingBytes(path);
        auto sidecar = std::filesystem::path(path);
        sidecar.replace_extension(".context.json");
        { std::ofstream stream(sidecar); stream << "preserve originating context"; }
        const std::string context = recordingBytes(sidecar);
        if (original.empty() || context.empty()) return fail("missing original fixture evidence");
        const auto forbiddenOutput = directory / "must-not-record";
        ControlledXRSource source;
        mdojo::TrackingPipelineConfig config;
        config.replayPath = path;
        config.enableXR = config.basicGame = config.mockGuardDrill = true;
        config.borrowedXRSource = &source;
        mdojo::TrackingPipeline pipeline(config);
        const bool expectedLoaded = !fixture.acceptedTimes.empty();
        const auto identity = pipeline.replayIdentity();
        if (pipeline.replaying() != expectedLoaded || identity.valid() != expectedLoaded ||
            pipeline.startupSource() != mdojo::TrackingStartupSource::Replay ||
            pipeline.beginRecording(forbiddenOutput.string()).status !=
                mdojo::TrackingPipeline::RecordingStartStatus::ReplayReadOnly) {
            return fail("playback fixture lost exclusive replay admission");
        }
        for (std::size_t i = 0; i < fixture.acceptedTimes.size(); ++i) {
            const auto result = pipeline.capture(0.0);
            const auto* sample = sampleOrFail(result, "representable replay instant was rejected");
            const std::size_t index = i % fixture.sourceTimes.size();
            if (!sample || sample->live || sample->endAfterSample ||
                sample->simulationTimeSeconds != fixture.acceptedTimes[i] ||
                !replay_clock_fixture::retainsSource(sample->frame, index, fixture.sourceTimes[index])) {
                return fail("pipeline changed accepted replay timing or source evidence");
            }
        }
        for (double offeredTime : {0.0, std::numeric_limits<double>::quiet_NaN(), 1.0}) {
            const auto result = pipeline.capture(offeredTime);
            const auto* failure = failureOrFail(result, "playback fault became a sample or clean EOF");
            if (!failure || failure->reason != (expectedLoaded
                    ? mdojo::TrackingPipeline::CaptureFailureReason::ReplayPlaybackFailed
                    : mdojo::TrackingPipeline::CaptureFailureReason::ReplayUnavailable) ||
                failure->replayFailure != fixture.failure ||
                failure->validationIssue != mdojo::TrackingFrameValidationIssue::None ||
                std::strcmp(mdojo::TrackingPipeline::captureFailureDetailName(*failure),
                            mdojo::replayPlaybackFailureName(fixture.failure)) != 0 ||
                pipeline.replaying() != expectedLoaded || pipeline.xrLive() ||
                pipeline.liveTrackedFrames() != 0 || source.calls != 0 || source.generationQueries != 0 ||
                pipeline.recording() || pipeline.recordingFailed() ||
                pipeline.replayIdentity().sessionId != identity.sessionId ||
                pipeline.replayIdentity().trackingFormatVersion != identity.trackingFormatVersion ||
                pipeline.replayIdentity().persistedFrameSize != identity.persistedFrameSize ||
                pipeline.beginRecording(forbiddenOutput.string()).status !=
                    mdojo::TrackingPipeline::RecordingStartStatus::ReplayReadOnly ||
                std::filesystem::exists(forbiddenOutput)) {
                std::fprintf(stderr, "playback-failure fixture: %s\n", fixture.name);
                return fail("playback failure changed provenance, fallback or recording policy");
            }
        }
        const auto& receipt = pipeline.shutdown();
        if (receipt.status != mdojo::RecordingFinalizationStatus::NotAttempted ||
            receipt.framesWritten != 0 || !receipt.completedPath.empty() ||
            receipt.completedSessionId != 0 || recordingBytes(path) != original ||
            recordingBytes(sidecar) != context || source.calls != 0 || source.generationQueries != 0 ||
            std::filesystem::exists(forbiddenOutput)) {
            return fail("faulted replay retirement wrote originating evidence");
        }
    }
    return true;
}

bool checkReplayBudgetConfiguration(const std::string& path) {
    const auto original = recordingBytes(path);
    const auto decoded = mdojo::readBinarySessionFrames(path);
    if (original.empty() || !decoded.ok || decoded.frames.size() != 1) {
        return fail("invalid configured-budget fixture");
    }
    const auto size = static_cast<std::uint64_t>(original.size());
    struct BudgetCase {
        std::optional<std::uint64_t> bytes;
        bool admitted;
    };
    const BudgetCase cases[] = {
        {0, false}, {size - 1, false}, {size, true},
        {std::numeric_limits<std::uint64_t>::max(), true}, {std::nullopt, true},
    };
    for (const auto& test : cases) {
        ControlledXRSource source;
        mdojo::TrackingPipelineConfig config;
        config.replayPath = path;
        config.replayMaxRecordingBytes = test.bytes;
        config.enableXR = config.basicGame = true;
        config.borrowedXRSource = &source;
        mdojo::TrackingPipeline pipeline(config);
        const auto result = pipeline.capture(0.0);
        if (pipeline.replaying() != test.admitted ||
            pipeline.startupSource() != mdojo::TrackingStartupSource::Replay ||
            pipeline.xrLive() || source.calls != 0 || source.generationQueries != 0) {
            return fail("configured budget changed selected replay or acquired fallback XR");
        }
        if (test.admitted) {
            const auto* sample = sampleOrFail(result, "adequate configured budget rejected replay");
            const auto identity = pipeline.replayIdentity();
            if (!sample || sample->live || pipeline.replayLoadError() != nullptr ||
                pipeline.replayFrameCount() != 1 ||
                identity.sessionId != decoded.identity.sessionId ||
                identity.trackingFormatVersion != decoded.identity.trackingFormatVersion ||
                identity.persistedFrameSize != decoded.identity.persistedFrameSize ||
                std::memcmp(&sample->frame, &decoded.frames.front(), sizeof(sample->frame)) != 0) {
                return fail("configured budget changed admitted canonical evidence");
            }
        } else {
            const auto* failure = failureOrFail(result, "insufficient configured budget admitted replay");
            const char* detail = pipeline.replayLoadError();
            if (!failure || failure->reason !=
                    mdojo::TrackingPipeline::CaptureFailureReason::ReplayUnavailable ||
                detail == nullptr || std::string(detail).find(
                    "session exceeds byte budget of " + std::to_string(*test.bytes)) != 0 ||
                pipeline.replayIdentity().valid() || pipeline.replayFrameCount() != 0) {
                return fail("configured budget was clamped, ignored or lost its diagnostic");
            }
        }
        if (pipeline.shutdown().status != mdojo::RecordingFinalizationStatus::NotAttempted ||
            recordingBytes(path) != original) {
            return fail("configured replay budget changed originating evidence");
        }
    }

    // A replay-only option cannot influence originating canonical admission.
    // Compare real mock and borrowed-live captures with and without the option.
    for (const bool live : {false, true}) {
        ControlledXRSource controlSource;
        ControlledXRSource limitedSource;
        mdojo::TrackingPipelineConfig config;
        config.enableXR = live;
        config.borrowedXRSource = &controlSource;
        mdojo::TrackingPipeline control(config);
        config.borrowedXRSource = &limitedSource;
        config.replayMaxRecordingBytes = 0;
        mdojo::TrackingPipeline limited(config);
        for (const double time : {0.0, 0.025}) {
            const auto controlResult = control.capture(time);
            const auto limitedResult = limited.capture(time);
            const auto* expected = sampleOrFail(controlResult, "originating control failed");
            const auto* actual = sampleOrFail(limitedResult, "replay-only zero budget blocked originating input");
            if (!expected || !actual || expected->live != live || actual->live != live ||
                control.replayLoadError() != nullptr || limited.replayLoadError() != nullptr ||
                control.startupSource() != limited.startupSource() ||
                controlSource.calls != limitedSource.calls ||
                controlSource.generationQueries != limitedSource.generationQueries ||
                std::memcmp(&expected->frame, &actual->frame, sizeof(actual->frame)) != 0) {
                return fail("replay-only budget changed originating canonical capture");
            }
        }
    }
    std::puts("tracking assurance: configured replay budgets and originating isolation PASS");
    return true;
}

bool checkReplayDecodedBudgetConfiguration(const std::filesystem::path& outDir) {
    using namespace mdojo;
    const auto path = replay_clock_fixture::write(outDir / "decoded-budget", {1.0, 1.1, 1.2, 1.3});
    const auto original = recordingBytes(path);
    const auto expected = readBinarySessionFrames(path);
    if (original.empty() || !expected.ok || expected.frames.size() != 4) {
        return fail("invalid pipeline decoded-budget fixture");
    }
    const std::uint64_t size = original.size();
    const std::uint64_t storage = expected.frames.size() * sizeof(TrackingFrame);
    constexpr auto unlimited = std::numeric_limits<std::uint64_t>::max();
    const auto forbidden = outDir / "decoded-must-not-record";
    struct BudgetCase {
        std::optional<std::uint64_t> input;
        std::optional<std::uint64_t> decoded;
        const char* rejection; // nullptr means admission is required.
    };
    const BudgetCase cases[] = {
        {std::nullopt, std::nullopt, nullptr}, {size, storage, nullptr},
        {size, storage - 1, "session exceeds decoded frame storage budget of "},
        {unlimited, 0, "session exceeds decoded frame storage budget of "},
        {size - 1, unlimited, "session exceeds byte budget of "},
        {unlimited, unlimited, nullptr},
    };
    for (const auto& test : cases) {
        const bool admitted = test.rejection == nullptr;
        ControlledXRSource source;
        TrackingPipelineConfig config;
        config.replayPath = path;
        config.replayMaxRecordingBytes = test.input;
        config.replayMaxDecodedFrameBytes = test.decoded;
        config.enableXR = config.basicGame = config.mockGuardDrill = true;
        config.borrowedXRSource = &source;
        TrackingPipeline pipeline(config);
        if (pipeline.replaying() != admitted ||
            pipeline.startupSource() != TrackingStartupSource::Replay ||
            pipeline.replayFrameCount() != (admitted ? 4U : 0U) ||
            pipeline.replayIdentity().valid() != admitted || pipeline.xrLive() ||
            pipeline.beginRecording(forbidden.string()).status !=
                TrackingPipeline::RecordingStartStatus::ReplayReadOnly) {
            return fail("decoded configuration changed readiness or exclusive replay policy");
        }
        for (std::size_t i = 0; i < expected.frames.size(); ++i) {
            const auto result = pipeline.capture(static_cast<double>(i));
            if (admitted) {
                const auto* sample = sampleOrFail(result, "adequate decoded budget rejected replay");
                const auto identity = pipeline.replayIdentity();
                if (!sample || sample->live || pipeline.replayLoadError() != nullptr ||
                    identity.sessionId != expected.identity.sessionId ||
                    identity.trackingFormatVersion != expected.identity.trackingFormatVersion ||
                    identity.persistedFrameSize != expected.identity.persistedFrameSize ||
                    std::memcmp(&sample->frame, &expected.frames[i], sizeof(TrackingFrame)) != 0) {
                    return fail("decoded configuration changed canonical replay evidence");
                }
            } else {
                const auto* failure = failureOrFail(result, "decoded rejection became sample/end");
                const char* error = pipeline.replayLoadError();
                if (!failure || failure->reason != TrackingPipeline::CaptureFailureReason::ReplayUnavailable ||
                    failure->replayFailure != ReplayPlaybackFailure::None || error == nullptr ||
                    std::string(error).find(test.rejection) != 0) {
                    return fail("decoded rejection lost cold-load diagnostic or typed precedence");
                }
            }
        }
        if (source.calls != 0 || source.generationQueries != 0 ||
            pipeline.liveTrackedFrames() != 0 || pipeline.recording() || pipeline.recordingFailed() ||
            pipeline.shutdown().status != RecordingFinalizationStatus::NotAttempted ||
            std::filesystem::exists(forbidden) || recordingBytes(path) != original) {
            return fail("decoded budget sampled fallback or mutated originating evidence");
        }
    }
    // Neither replay resource limit may affect originating canonical admission.
    for (const bool live : {false, true}) {
        ControlledXRSource controlSource, limitedSource;
        TrackingPipelineConfig config;
        config.enableXR = live;
        config.borrowedXRSource = &controlSource;
        TrackingPipeline control(config);
        config.borrowedXRSource = &limitedSource;
        config.replayMaxRecordingBytes = config.replayMaxDecodedFrameBytes = 0;
        TrackingPipeline limited(config);
        for (const double time : {0.0, 0.025}) {
            const auto controlResult = control.capture(time);
            const auto limitedResult = limited.capture(time);
            const auto* expectedSample = sampleOrFail(controlResult, "originating budget control failed");
            const auto* sample = sampleOrFail(limitedResult, "zero decoded budget blocked originating input");
            if (!expectedSample || !sample || sample->live != live ||
                limited.replayLoadError() != nullptr ||
                control.startupSource() != limited.startupSource() ||
                controlSource.calls != limitedSource.calls ||
                controlSource.generationQueries != limitedSource.generationQueries ||
                std::memcmp(&sample->frame, &expectedSample->frame, sizeof(TrackingFrame)) != 0) {
                return fail("decoded replay-only configuration changed originating evidence");
            }
        }
    }
    std::puts("decoded pipeline: independent budgets, exclusive rejection and originating isolation PASS");
    return true;
}

bool checkPlaybackFaultHasNoLoadDiagnostic(const std::filesystem::path& outDir) {
    const auto fixture = replay_clock_fixture::cases()[2];  // Accepted load, later clock overflow.
    const auto path = replay_clock_fixture::write(outDir / "diagnostic-clock", fixture.sourceTimes);
    if (path.empty()) return fail("could not write diagnostic clock fixture");
    const auto original = recordingBytes(path);
    mdojo::TrackingPipelineConfig config;
    config.replayPath = path;
    mdojo::TrackingPipeline pipeline(config);
    for (const auto time : fixture.acceptedTimes) {
        const auto result = pipeline.capture(0.0);
        const auto* sample = sampleOrFail(result, "diagnostic clock fixture failed before its fault");
        if (!sample || sample->simulationTimeSeconds != time || pipeline.replayLoadError() != nullptr) {
            return fail("admitted playback exposed a cold-load diagnostic");
        }
    }
    const auto result = pipeline.capture(0.0);
    const auto* failure = failureOrFail(result, "diagnostic clock fixture did not fault");
    if (!failure || failure->reason != mdojo::TrackingPipeline::CaptureFailureReason::ReplayPlaybackFailed ||
        failure->replayFailure != fixture.failure || !pipeline.replaying() ||
        pipeline.replayLoadError() != nullptr || recordingBytes(path) != original) {
        return fail("later playback fault became a cold-load error or changed its source");
    }
    std::puts("tracking assurance: playback fault stays distinct from cold-load diagnostic PASS");
    return true;
}

bool checkRejectedReplayStaysExclusive(const std::filesystem::path& outDir) {
    const auto fixtures = outDir / "rejected-replay";
    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config writerConfig;
    writerConfig.outputDirectory = (fixtures / "origin").string();
    if (!writer.beginSession(writerConfig) || !writer.pushFrame(mdojo::TrackingFrame{}) ||
        !writer.endSession()) return fail("could not create replay-admission fixture");
    const std::string original = recordingBytes(writer.filePath());
    if (original.size() <= sizeof(mdojo::SessionFileHeader)) {
        return fail("replay-admission fixture has no complete frame");
    }

    const auto missing = fixtures / "missing.mdojoxr";
    const auto corrupt = fixtures / "corrupt.mdojoxr";
    const auto empty = fixtures / "empty.mdojoxr";
    std::string corruptBytes = original;
    corruptBytes.back() ^= 1;  // Complete container, mismatched footer CRC.
    for (const auto& [path, bytes] : {
             std::pair{corrupt, corruptBytes},
             std::pair{empty, original.substr(0, sizeof(mdojo::SessionFileHeader))}}) {
        std::ofstream stream(path, std::ios::binary);
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!stream) return fail("could not write rejected-replay fixture");
    }

    struct RejectionCase {
        std::filesystem::path path;
        std::optional<std::uint64_t> budget;
        const char* diagnosticPrefix;
    };
    const RejectionCase cases[] = {
        {missing, std::nullopt, "cannot open session:"},
        {corrupt, std::nullopt, "chunk footer CRC mismatch"},
        {empty, std::nullopt, "replay session has no verified frames:"},
        {writer.filePath(), original.size() - 1, "session exceeds byte budget of"},
        {fixtures / (std::string(150, 'x') + ".mdojoxr"), std::nullopt, "cannot open session:"},
    };
    for (const auto& test : cases) {
        const auto& path = test.path;
        auto sidecar = path;
        sidecar.replace_extension(".context.json");
        { std::ofstream stream(sidecar); stream << "preserve originating evidence"; }
        const auto sidecarBytes = recordingBytes(sidecar);
        const bool existed = std::filesystem::exists(path);
        const auto bytes = recordingBytes(path);
        const auto recordingDir = fixtures / (path.stem().string() + "-must-not-record");
        ControlledXRSource source;
        mdojo::TrackingPipelineConfig config;
        config.replayPath = path.string();
        config.replayMaxRecordingBytes = test.budget;
        config.enableXR = config.basicGame = config.mockGuardDrill = true;
        config.borrowedXRSource = &source;
        mdojo::QuestRunReport report;
        report.exitStatus = 0;
        mdojo::QuestRunReport earlier;
        earlier.failOperation(mdojo::OperationalFailureStage::AndroidStartup, "earlier startup failure");
        std::string diagnostic;
        {  // The real fixed-storage report must outlive its borrowed text producer.
            mdojo::TrackingPipeline pipeline(config);
            if (pipeline.replaying() || pipeline.xrLive() || pipeline.replayFrameCount() != 0 ||
                pipeline.startupSource() != mdojo::TrackingStartupSource::Replay ||
                source.calls != 0 || source.generationQueries != 0) {
                return fail("rejected replay acquired fallback state or changed selected source");
            }
            const char* detail = pipeline.replayLoadError();
            if (detail == nullptr || std::string(detail).find(test.diagnosticPrefix) != 0) {
                return fail("rejected replay lost its actual cold-load cause");
            }
            diagnostic = detail;
            report.failOperation(mdojo::OperationalFailureStage::SessionPreparation,
                                 "requested replay unavailable", detail);
            earlier.failOperation(mdojo::OperationalFailureStage::SessionPreparation,
                                  "requested replay unavailable", detail);
            for (double time : {0.0, std::numeric_limits<double>::quiet_NaN(), 1.0}) {
                if (pipeline.beginRecording(recordingDir.string()).status !=
                    mdojo::TrackingPipeline::RecordingStartStatus::ReplayReadOnly) {
                    return fail("rejected replay allowed an originating recording attempt");
                }
                const auto result = pipeline.capture(time);
                const auto* failure = failureOrFail(result, "rejected replay returned a frame/end");
                if (!failure || failure->reason !=
                        mdojo::TrackingPipeline::CaptureFailureReason::ReplayUnavailable ||
                    failure->validationIssue != mdojo::TrackingFrameValidationIssue::None ||
                    pipeline.recording() || pipeline.recordingFailed() ||
                    pipeline.liveTrackedFrames() != 0 || source.calls != 0 ||
                    source.generationQueries != 0 || std::filesystem::exists(recordingDir)) {
                    return fail("rejected replay sampled fallback, wrote evidence or lost typed precedence");
                }
            }
            const auto& receipt = pipeline.shutdown();
            const auto retired = pipeline.capture(0.0);
            const auto* failure = failureOrFail(retired, "retired rejected replay returned a frame/end");
            if (receipt.status != mdojo::RecordingFinalizationStatus::NotAttempted ||
                receipt.failureStage != mdojo::RecordingFailureStage::None ||
                !receipt.completedPath.empty() || receipt.completedSessionId != 0 ||
                receipt.framesWritten != 0 || &receipt != &pipeline.shutdown() ||
                !failure || failure->reason != mdojo::TrackingPipeline::CaptureFailureReason::PipelineRetired ||
                pipeline.beginRecording(recordingDir.string()).status !=
                    mdojo::TrackingPipeline::RecordingStartStatus::PipelineRetired ||
                source.calls != 0 || source.generationQueries != 0 ||
                std::filesystem::exists(recordingDir) ||
                std::filesystem::exists(path) != existed || recordingBytes(path) != bytes ||
                sidecarBytes.empty() || recordingBytes(sidecar) != sidecarBytes ||
                recordingBytes(writer.filePath()) != original) {
                return fail("rejected replay retirement changed provenance or originating artifacts");
            }
            if (pipeline.replayLoadError() == nullptr || diagnostic != pipeline.replayLoadError()) {
                return fail("capture or retirement invalidated the borrowed load diagnostic");
            }
        }
        const auto& retained = report.firstFailure;
        const auto capacity = retained.detail.size() - 1;
        if (report.exitStatus != 1 ||
            retained.stage != mdojo::OperationalFailureStage::SessionPreparation ||
            retained.resultKind != mdojo::OperationalResultKind::None || retained.result != 0 ||
            retained.nativeStage != 0 || std::string(retained.message.data()) != "requested replay unavailable" ||
            std::string(retained.detail.data()) != diagnostic.substr(0, capacity) ||
            retained.detail[std::min(diagnostic.size(), capacity)] != '\0' ||
            retained.textTruncated != (diagnostic.size() > capacity) ||
            report.hasActiveTermination || report.finalizationAttempted || report.finalizationCompleted ||
            earlier.firstFailure.stage != mdojo::OperationalFailureStage::AndroidStartup ||
            std::string(earlier.firstFailure.message.data()) != "earlier startup failure" ||
            earlier.firstFailure.detail[0] != '\0' || earlier.firstFailure.textTruncated ||
            source.calls != 0 || source.generationQueries != 0) {
            return fail("copied replay diagnostic lost lifetime, bounds or first-cause semantics");
        }
    }
    std::puts("tracking assurance: rejected replay exclusivity and diagnostic ownership PASS (five cases)");
    return checkReplayBudgetConfiguration(writer.filePath()) && checkPlaybackFaultHasNoLoadDiagnostic(fixtures);
}

bool checkLateRecordingCannotStart(const std::filesystem::path& outDir) {
    for (int kind = 0; kind < 3; ++kind) {
        ControlledXRSource source;
        mdojo::TrackingPipelineConfig config;
        config.basicGame = kind == 1;
        config.enableXR = kind == 2;
        config.borrowedXRSource = &source;
        mdojo::TrackingPipeline pipeline(config);
        const auto first = pipeline.capture(0.0);
        const auto* initial = sampleOrFail(first, "late-start fixture did not admit a first frame");
        if (!initial || initial->frame.frameIndex != 0) {
            return fail("late-start fixture did not begin at canonical index zero");
        }
        const auto directory = outDir / ("late-start-" + std::to_string(kind));
        for (const auto policy : {mdojo::RecordingPolicy::Required, mdojo::RecordingPolicy::BestEffort}) {
            const auto admission = mdojo::admitSessionRecording(pipeline, policy, directory.string());
            if (!admission.attempted || admission.started ||
                admission.blocksRun != mdojo::recordingRequired(policy) ||
                admission.status != mdojo::TrackingPipeline::RecordingStartStatus::CaptureAlreadyStarted ||
                std::strcmp(mdojo::TrackingPipeline::recordingStartStatusName(admission.status),
                            "capture-already-started") != 0 ||
                pipeline.recording() || pipeline.recordingFailed() || std::filesystem::exists(directory)) {
                return fail("late recording start changed writer health, artifacts or host policy");
            }
        }
        const auto next = pipeline.capture(.02);
        const auto* accepted = sampleOrFail(next, "late-start denial stopped tracking");
        if (!accepted || accepted->frame.frameIndex != 1 ||
            accepted->frame.appTimeSeconds != .02 ||
            accepted->frame.sourceKind != initial->frame.sourceKind ||
            source.calls != (kind == 2 ? 2 : 0)) {
            return fail("late-start denial changed canonical sequence or selected source");
        }
        const auto& receipt = pipeline.shutdown();
        if (receipt.status != mdojo::RecordingFinalizationStatus::NotAttempted ||
            receipt.failureStage != mdojo::RecordingFailureStage::None ||
            !receipt.completedPath.empty() || receipt.completedSessionId != 0 ||
            receipt.framesWritten != 0 || &receipt != &pipeline.shutdown() ||
            pipeline.beginRecording(directory.string()).status !=
                mdojo::TrackingPipeline::RecordingStartStatus::PipelineRetired ||
            std::filesystem::exists(directory)) {
            return fail("late-start denial became a writer attempt at retirement");
        }
    }
    std::puts("tracking assurance: late recording admission PASS (mock/desktop/live)");
    return true;
}

bool checkRejectedCaptureKeepsRecordingAdmissionOpen(const std::filesystem::path& outDir) {
    ControlledXRSource source;
    mdojo::TrackingPipelineConfig config;
    config.enableXR = true;
    config.borrowedXRSource = &source;
    mdojo::TrackingPipeline pipeline(config);
    const auto invalidTime = pipeline.capture(std::numeric_limits<double>::quiet_NaN());
    const auto* timeFailure = failureOrFail(invalidTime, "invalid first time admitted a frame");
    if (!timeFailure || timeFailure->reason !=
            mdojo::TrackingPipeline::CaptureFailureReason::InvalidCaptureTime || source.calls != 0) {
        return fail("invalid first time sampled a source or lost its typed failure");
    }
    source.next.head.position[0] = std::numeric_limits<float>::quiet_NaN();
    const auto invalidPose = pipeline.capture(0.0);
    const auto* poseFailure = failureOrFail(invalidPose, "invalid first pose admitted a frame");
    if (!poseFailure || poseFailure->reason !=
            mdojo::TrackingPipeline::CaptureFailureReason::InvalidTrackingSample ||
        poseFailure->validationIssue != mdojo::TrackingFrameValidationIssue::NonFiniteValue ||
        source.calls != 1 || pipeline.liveTrackedFrames() != 0 || pipeline.recordingFailed()) {
        return fail("invalid first pose committed accepted-source state");
    }
    source.next.head.position[0] = 0.0f;
    if (!pipeline.beginRecording((outDir / "admission-after-rejection").string()).started()) {
        return fail("rejected candidates incorrectly closed first recording admission");
    }
    const auto result = pipeline.capture(.02);
    const auto* accepted = sampleOrFail(result, "valid sample did not recover after startup rejections");
    if (!accepted || accepted->frame.frameIndex != 0 || !accepted->live ||
        source.calls != 2 || pipeline.liveTrackedFrames() != 1) {
        return fail("startup rejections changed canonical index or live-frame admission");
    }
    if (pipeline.beginRecording((outDir / "duplicate-after-acceptance").string()).status !=
        mdojo::TrackingPipeline::RecordingStartStatus::AlreadyAttempted) {
        return fail("accepted frame hid prior-attempt precedence behind late-start rejection");
    }
    const auto& receipt = pipeline.shutdown();
    const auto read = mdojo::readBinarySessionFrames(std::string(receipt.completedPath));
    if (!receipt.completed() || receipt.framesWritten != 1 || !read.ok ||
        read.droppedTrailingChunk || read.frames.size() != 1 || read.frames[0].frameIndex != 0 ||
        read.frames[0].appTimeSeconds != .02 ||
        std::filesystem::exists(outDir / "duplicate-after-acceptance")) {
        return fail("rejected candidates polluted the originating recording");
    }
    std::puts("tracking assurance: rejected capture preserves recording admission PASS");
    return true;
}

bool checkRetiredCapture(mdojo::TrackingPipeline& pipeline, ControlledXRSource& source,
                         const std::filesystem::path& evidence) {
    const auto* receipt = &pipeline.shutdown();
    const auto savedReceipt = *receipt;
    const std::string savedPath(receipt->completedPath);
    const auto before = pipeline.guidedReachCalibrationState();
    const auto summary = pipeline.guidedReachCalibrationSummary();
    const auto liveFrames = pipeline.liveTrackedFrames();
    const auto replayFrames = pipeline.replayFrameCount();
    const int calls = source.calls;
    const std::string bytes = recordingBytes(evidence);
    if (bytes.empty()) return fail("retirement fixture evidence is missing");

    for (double time : {0.05, std::numeric_limits<double>::quiet_NaN(), -1.0}) {
        const auto result = pipeline.capture(time);
        const auto* failure = failureOrFail(result, "retired pipeline returned a frame/end");
        if (!failure || failure->reason !=
                mdojo::TrackingPipeline::CaptureFailureReason::PipelineRetired ||
            failure->validationIssue != mdojo::TrackingFrameValidationIssue::None ||
            source.calls != calls || pipeline.liveTrackedFrames() != liveFrames ||
            pipeline.replayFrameCount() != replayFrames ||
            !sameCalibrationState(before, pipeline.guidedReachCalibrationState()) ||
            !sameCalibrationSummary(summary, pipeline.guidedReachCalibrationSummary())) {
            return fail("retired capture sampled a source or changed accepted facts");
        }
    }
    const auto& after = pipeline.shutdown();
    if (&after != receipt || after.status != savedReceipt.status ||
        after.failureStage != savedReceipt.failureStage || after.completedPath != savedPath ||
        after.completedSessionId != savedReceipt.completedSessionId ||
        after.framesWritten != savedReceipt.framesWritten || pipeline.xrLive() ||
        pipeline.recording() || recordingBytes(evidence) != bytes) {
        return fail("retired capture changed recording bytes or final receipt");
    }
    return true;
}

bool checkAllSourcesStopAtRetirement(const std::filesystem::path& outDir) {
    for (int kind = 0; kind < 3; ++kind) {
        ControlledXRSource source;
        mdojo::TrackingPipelineConfig config;
        config.basicGame = kind == 1;
        config.enableXR = kind == 2;
        config.borrowedXRSource = &source;
        config.guidedReachCalibration = true;
        mdojo::TrackingPipeline pipeline(config);
        if (!pipeline.beginRecording((outDir / ("retired-" + std::to_string(kind))).string())
                 .started()) return fail("retirement recording did not start");
        if (!sampleOrFail(pipeline.capture(0.0), "retirement fixture capture failed")) return false;
        const auto& receipt = pipeline.shutdown();
        if (!receipt.completed() || receipt.framesWritten != 1) {
            return fail("retirement fixture recording did not finalize");
        }
        const std::string path(receipt.completedPath);
        if (!checkRetiredCapture(pipeline, source, path)) return false;

        // Retire with the persisted frame still unread: EOF must not hide a
        // replay branch which continues consuming frames after finalization.
        mdojo::TrackingPipelineConfig replayConfig;
        replayConfig.replayPath = path;
        replayConfig.replayOnce = true;
        replayConfig.enableXR = true;
        replayConfig.borrowedXRSource = &source;
        mdojo::TrackingPipeline replay(replayConfig);
        if (!replay.replaying() || replay.replayFrameCount() != 1 ||
            replay.shutdown().status != mdojo::RecordingFinalizationStatus::NotAttempted ||
            !checkRetiredCapture(replay, source, path)) return false;
    }
    std::puts("tracking assurance: terminal retirement PASS");
    return true;
}

bool checkCalibrationAdmissionIsAtomic(const std::filesystem::path& outDir) {
    ControlledXRSource source;
    mdojo::TrackingPipelineConfig config;
    config.enableXR = config.guidedReachCalibration = true;
    config.borrowedXRSource = &source;
    config.liveReachReferenceM = 0.65f;
    mdojo::TrackingPipeline pipeline(config);
    if (!pipeline.beginRecording((outDir / "calibration-admission").string()).started()) {
        return fail("calibration admission recording did not start");
    }
    source.press(true);
    source.next.leftState.trigger = std::numeric_limits<float>::quiet_NaN();
    if (!rejectWithoutCalibrationMutation(pipeline, 0.0)) return false;
    source.next.leftState.trigger = 0.0f;
    std::uint64_t accepted = 0;
    if (!acceptLive(pipeline, 0.0, accepted++, 0.65f)) return false;
    source.next.leftState.trigger = std::numeric_limits<float>::quiet_NaN();
    if (!rejectWithoutCalibrationMutation(pipeline, 0.025)) return false;
    source.next.leftState.trigger = 0.0f;
    if (!acceptLive(pipeline, 0.025, accepted++, 0.65f)) return false;
    // Dense real observations qualify the hold within the acquisition cadence.
    for (int i = 1; i <= 24; ++i) {
        if (!acceptLive(pipeline, 0.025 + i * 0.05, accepted++, 0.65f)) return false;
    }
    source.press(false);
    source.next.leftState.trigger = std::numeric_limits<float>::quiet_NaN();
    if (!rejectWithoutCalibrationMutation(pipeline, 1.25)) return false;
    source.next.leftState.trigger = 0.0f;
    if (!acceptLive(pipeline, 1.25, accepted++, 0.72f) ||
        !acceptLive(pipeline, 1.275, accepted++, 0.72f)) return false;
    const auto summary = pipeline.guidedReachCalibrationSummary();
    if (summary.attempts != 1 || summary.commits != 1 || summary.interruptions != 0 ||
        pipeline.guidedReachCalibrationState().outcomeRevision != 1) {
        return fail("accepted release did not publish exactly one calibration outcome");
    }
    const auto& receipt = pipeline.shutdown();
    if (!receipt.completed() || receipt.framesWritten != accepted) {
        return fail("rejected calibration candidate reached recorder");
    }
    const auto recorded = mdojo::readBinarySessionFrames(std::string(receipt.completedPath));
    if (!recorded.ok || recorded.droppedTrailingChunk || recorded.frames.size() != accepted) {
        return fail("calibration recording failed integrity/count validation");
    }
    for (std::size_t i = 0; i < recorded.frames.size(); ++i) {
        const auto& frame = recorded.frames[i];
        const float reference = i + 2 < recorded.frames.size() ? 0.65f : 0.72f;
        if (frame.frameIndex != i || frame.sourceKind !=
                static_cast<uint8_t>(mdojo::TrackingSourceKind::LiveXR) ||
            std::fabs(frame.bodyCalibration.reachReferenceM - reference) > 1.0e-5f) {
            return fail("persisted calibration crossed the wrong admission boundary");
        }
    }
    std::puts("tracking assurance: canonical calibration admission PASS");
    return true;
}

bool checkAcquisitionResetWaitsForAdmission() {
    ControlledXRSource source;
    mdojo::TrackingPipelineConfig config;
    config.enableXR = config.guidedReachCalibration = true;
    config.borrowedXRSource = &source;
    config.liveReachReferenceM = 0.65f;
    mdojo::TrackingPipeline pipeline(config);
    source.press(true);
    if (!acceptLive(pipeline, 0.0, 0, 0.65f) ||
        !acceptLive(pipeline, 0.05, 1, 0.65f)) return false;
    source.generation = 1;
    source.next.leftState.trigger = std::numeric_limits<float>::quiet_NaN();
    if (!rejectWithoutCalibrationMutation(pipeline, 0.10) ||
        !rejectWithoutCalibrationMutation(pipeline, 0.125)) return false;
    source.next.leftState.trigger = 0.0f;
    source.press(false);
    // An admitted retry earlier than the rejected offers also proves they did
    // not advance the accepted source-time baseline.
    if (!acceptLive(pipeline, 0.10, 2, 0.65f, true) ||
        !acceptLive(pipeline, 0.15, 3, 0.65f)) return false;
    const auto state = pipeline.guidedReachCalibrationState();
    const auto summary = pipeline.guidedReachCalibrationSummary();
    if (summary.attempts != 1 || summary.commits != 0 || summary.interruptions != 1 ||
        state.outcomeRevision != 1 || state.rejection !=
            mdojo::GuidedReachCalibrationRejection::TrackingUnavailable) {
        return fail("acquisition reset did not interrupt the old hold exactly once");
    }
    std::puts("tracking assurance: admitted acquisition reset PASS");
    return true;
}

bool checkFallbackInterruptsOnlyAfterAdmission(const std::filesystem::path& outDir) {
    ControlledXRSource source;
    mdojo::TrackingPipelineConfig config;
    config.enableXR = config.guidedReachCalibration = config.basicGame = true;
    config.borrowedXRSource = &source;
    config.liveReachReferenceM = 0.65f;
    mdojo::TrackingPipeline pipeline(config);
    if (!pipeline.beginRecording((outDir / "calibration-fallback").string()).started()) {
        return fail("calibration fallback recording did not start");
    }
    std::uint64_t accepted = 0;
    source.press(true);
    for (int i = 0; i <= 22; ++i) {
        if (!acceptLive(pipeline, i * 0.05, accepted++, 0.65f)) return false;
    }
    source.press(false);
    if (!acceptLive(pipeline, 1.15, accepted++, 0.72f)) return false;
    source.next.rightPose.position[0] = 0.80f;
    source.press(true);
    if (!acceptLive(pipeline, 1.20, accepted++, 0.72f) ||
        !acceptLive(pipeline, 1.25, accepted++, 0.72f)) return false;
    source.status = mdojo::OpenXRSampleStatus::TemporarilyUnavailable;
    mdojo::DesktopInputState input;
    input.aimX = std::numeric_limits<float>::quiet_NaN();
    pipeline.setDesktopInput(input);
    if (!rejectWithoutCalibrationMutation(pipeline, 1.30)) return false;
    pipeline.setDesktopInput({});
    const std::uint64_t fallbackIndex = accepted;
    for (double time : {1.30, 1.35}) {
        const auto result = pipeline.capture(time);
        const auto* sample = sampleOrFail(result, "temporary XR fallback was not admitted");
        if (!sample || sample->live || !pipeline.xrLive() ||
            sample->frame.frameIndex != accepted++ ||
            sample->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::Desktop) ||
            !mdojo::reachReferenceAvailable(sample->frame.bodyCalibration) ||
            sample->frame.bodyCalibration.source !=
                static_cast<uint8_t>(mdojo::BodyCalibrationSource::SyntheticAuthored)) {
            return fail("fallback lost its own source/calibration provenance");
        }
        const auto state = pipeline.guidedReachCalibrationState();
        const auto summary = pipeline.guidedReachCalibrationSummary();
        if (state.phase != mdojo::GuidedReachCalibrationPhase::Unavailable ||
            state.outcomeRevision != 2 || summary.attempts != 2 || summary.commits != 1 ||
            summary.interruptions != 1 || std::fabs(summary.lastReferenceM - 0.72f) > 1.0e-5f) {
            return fail("accepted fallback did not cancel one hold and retain live reference");
        }
    }
    source.status = mdojo::OpenXRSampleStatus::Sampled;
    source.press(false);
    if (!acceptLive(pipeline, 1.40, accepted++, 0.72f) ||
        pipeline.guidedReachCalibrationSummary().commits != 1) {
        return fail("XR return completed the canceled hold or replaced live reference");
    }
    source.press(true);
    for (int i = 0; i <= 22; ++i) {
        if (!acceptLive(pipeline, 1.45 + i * 0.05, accepted++, 0.72f)) return false;
    }
    source.press(false);
    if (!acceptLive(pipeline, 2.60, accepted++, 0.80f)) return false;
    const auto summary = pipeline.guidedReachCalibrationSummary();
    if (summary.attempts != 3 || summary.commits != 2 || summary.interruptions != 1 ||
        pipeline.guidedReachCalibrationState().outcomeRevision != 3) {
        return fail("fresh resumed hold did not commit exactly once");
    }
    const auto& receipt = pipeline.shutdown();
    const auto recorded = mdojo::readBinarySessionFrames(std::string(receipt.completedPath));
    if (!receipt.completed() || receipt.framesWritten != accepted || !recorded.ok ||
        recorded.droppedTrailingChunk || recorded.frames.size() != accepted) {
        return fail("fallback recording failed integrity/count validation");
    }
    for (std::size_t i = 0; i < recorded.frames.size(); ++i) {
        const auto& frame = recorded.frames[i];
        const bool fallback = i == fallbackIndex || i == fallbackIndex + 1;
        if (frame.frameIndex != i || frame.sourceKind != static_cast<uint8_t>(fallback
                ? mdojo::TrackingSourceKind::Desktop : mdojo::TrackingSourceKind::LiveXR) ||
            frame.bodyCalibration.source != static_cast<uint8_t>(fallback
                ? mdojo::BodyCalibrationSource::SyntheticAuthored
                : mdojo::BodyCalibrationSource::UserMeasured)) {
            return fail("persisted fallback/live calibration provenance changed");
        }
    }
    std::puts("tracking assurance: admitted fallback interruption PASS");
    return true;
}

bool checkCalibrationCadenceRemainsInsideAdmission(const std::filesystem::path& outDir) {
    ControlledXRSource source;
    mdojo::TrackingPipelineConfig config;
    config.enableXR = config.guidedReachCalibration = true;
    config.borrowedXRSource = &source;
    config.liveReachReferenceM = 0.65f;
    mdojo::TrackingPipeline pipeline(config);
    if (!pipeline.beginRecording((outDir / "calibration-cadence").string()).started()) {
        return fail("calibration cadence recording did not start");
    }
    std::uint64_t accepted = 0;
    source.press(true);
    if (!acceptLive(pipeline, 0.0, accepted++, 0.65f) ||
        !acceptLive(pipeline, 0.05, accepted++, 0.65f)) return false;
    source.next.leftState.trigger = std::numeric_limits<float>::quiet_NaN();
    // A rejected candidate may privately detect a gap, but cannot publish its
    // interruption or move the accepted observation-time baseline forward.
    if (!rejectWithoutCalibrationMutation(pipeline, 0.50)) return false;
    source.next.leftState.trigger = 0.0f;
    if (!acceptLive(pipeline, 0.10, accepted++, 0.65f) ||
        pipeline.guidedReachCalibrationSummary().interruptions != 0 ||
        pipeline.guidedReachCalibrationState().sampleCount != 3) {
        return fail("rejected gap altered the accepted calibration cadence");
    }
    source.press(false);
    // Canonical source time remains truthful even when acquisition cannot
    // treat the missing interval as observed hold time.
    if (!acceptLive(pipeline, 1.20, accepted++, 0.65f) ||
        pipeline.guidedReachCalibrationSummary().commits != 0 ||
        pipeline.guidedReachCalibrationSummary().interruptions != 1) {
        return fail("admitted live gap committed unobserved calibration");
    }
    source.press(true);
    for (int i = 0; i <= 22; ++i) {
        if (!acceptLive(pipeline, 1.25 + i * 0.05, accepted++, 0.65f)) return false;
    }
    source.press(false);
    if (!acceptLive(pipeline, 2.40, accepted++, 0.72f)) return false;
    const auto& receipt = pipeline.shutdown();
    const auto recorded = mdojo::readBinarySessionFrames(std::string(receipt.completedPath));
    if (!receipt.completed() || receipt.framesWritten != accepted || !recorded.ok ||
        recorded.droppedTrailingChunk || recorded.frames.size() != accepted ||
        recorded.frames[3].appTimeSeconds != 1.20 ||
        recorded.frames[3].bodyCalibration.reachReferenceM != 0.65f ||
        std::fabs(recorded.frames.back().bodyCalibration.reachReferenceM - 0.72f) > 1.0e-5f) {
        return fail("cadence repair rewrote recording time or calibration provenance");
    }
    std::puts("tracking assurance: calibration observation cadence PASS");
    return true;
}

bool checkDesktopCandidateRollback(const std::filesystem::path& outDir) {
    using namespace mdojo;
    TrackingPipelineConfig config;
    config.basicGame = true;
    TrackingPipeline candidate(config), control(config);
    if (!candidate.beginRecording((outDir / "desktop-candidate-rollback").string()).started())
        return fail("desktop rollback recording did not start");
    const auto initial = candidate.capture(0.0);
    const auto baselineInitial = control.capture(0.0);
    if (!sampleOrFail(initial, "desktop rollback initial frame missing") ||
        !sampleOrFail(baselineInitial, "desktop rollback control frame missing")) return false;

    DesktopInputState input;
    input.moveX = 1.0f;
    input.autoSwing = true;
    input.aimX = std::numeric_limits<float>::quiet_NaN();
    candidate.setDesktopInput(input);
    const auto rejected = candidate.capture(0.1);
    const auto* failure = failureOrFail(rejected, "malformed desktop candidate was admitted");
    if (!failure || failure->reason != TrackingPipeline::CaptureFailureReason::InvalidTrackingSample ||
        failure->validationIssue != TrackingFrameValidationIssue::NonFiniteValue)
        return fail("malformed desktop candidate lost its typed failure");

    // The rejected candidate would have moved the root and started a random
    // swing. A clean control never sampled it; recovery must match both states.
    input.aimX = 0.0f;
    candidate.setDesktopInput(input);
    control.setDesktopInput(input);
    const auto recovered = candidate.capture(0.2);
    const auto expected = control.capture(0.2);
    const auto* actualSample = sampleOrFail(recovered, "desktop candidate failed to recover");
    const auto* expectedSample = sampleOrFail(expected, "desktop control failed to recover");
    if (!actualSample || !expectedSample) return false;
    const auto& a = actualSample->frame;
    const auto& b = expectedSample->frame;
    if (a.frameIndex != 1 || a.sourceTimestampNs != b.sourceTimestampNs ||
        a.sourceKind != b.sourceKind ||
        !std::equal(std::begin(a.headsetPose.position), std::end(a.headsetPose.position),
                    std::begin(b.headsetPose.position)) ||
        !std::equal(std::begin(a.rightControllerPose.position), std::end(a.rightControllerPose.position),
                    std::begin(b.rightControllerPose.position)) ||
        !std::equal(std::begin(a.rightControllerPose.orientation), std::end(a.rightControllerPose.orientation),
                    std::begin(b.rightControllerPose.orientation)) ||
        a.rightController.buttons != b.rightController.buttons ||
        a.rightController.trigger != b.rightController.trigger)
        return fail("rejected desktop candidate changed recovered movement or swing state");

    const auto receipt = candidate.shutdown();
    const auto recorded = readBinarySessionFrames(std::string(receipt.completedPath));
    if (!receipt.completed() || receipt.framesWritten != 2 || !recorded.ok ||
        recorded.droppedTrailingChunk || recorded.frames.size() != 2 ||
        recorded.frames[0].frameIndex != 0 || recorded.frames[1].frameIndex != 1 ||
        recorded.frames[1].appTimeSeconds != 0.2 ||
        recorded.frames[1].rightControllerPose.orientation[1] != b.rightControllerPose.orientation[1])
        return fail("rejected desktop candidate changed recorded evidence");
    return true;
}

bool checkSyntheticTimestampBoundaries() {
    using namespace mdojo;
    constexpr double limitNs = 0x1p63;
    const double positiveLimit = limitNs / 1.0e9;
    // Adjacent representable seconds need not produce distinct rounded ns.
    double inside = positiveLimit;
    while (inside * 1.0e9 >= limitNs) inside = std::nextafter(inside, 0.0);
    double outside = inside;
    while (outside * 1.0e9 < limitNs)
        outside = std::nextafter(outside, std::numeric_limits<double>::infinity());
    double negativeInside = -positiveLimit;
    while (negativeInside * 1.0e9 < -limitNs)
        negativeInside = std::nextafter(negativeInside, 0.0);
    double negativeOutside = negativeInside;
    while (negativeOutside * 1.0e9 >= -limitNs)
        negativeOutside = std::nextafter(negativeOutside, -std::numeric_limits<double>::infinity());

    for (bool desktop : {false, true}) {
        for (double time : {inside, negativeInside}) {
            TrackingPipelineConfig config;
            config.basicGame = desktop;
            TrackingPipeline pipeline(config);
            const auto result = pipeline.capture(time);
            const auto* sample = sampleOrFail(result, "representable synthetic timestamp rejected");
            if (!sample || sample->frame.sourceTimestampNs != static_cast<std::int64_t>(time * 1.0e9))
                return fail("representable synthetic timestamp was not preserved");
        }
        for (double time : {outside, negativeOutside}) {
            TrackingPipelineConfig config;
            config.basicGame = desktop;
            TrackingPipeline pipeline(config);
            const auto result = pipeline.capture(time);
            const auto* failure = failureOrFail(result, "out-of-range synthetic timestamp admitted");
            if (!failure || failure->reason != TrackingPipeline::CaptureFailureReason::InvalidCaptureTime)
                return fail("out-of-range synthetic timestamp lost typed failure");
            const auto recovery = pipeline.capture(0.0);
            const auto* sample = sampleOrFail(recovery, "synthetic timestamp rejection did not recover");
            if (!sample || sample->frame.frameIndex != 0)
                return fail("synthetic timestamp rejection consumed a frame");
        }
    }
    return true;
}

bool checkExtremeLiveToDesktopGap() {
    using namespace mdojo;
    ControlledXRSource source;
    TrackingPipelineConfig config;
    config.basicGame = true;
    config.enableXR = true;
    config.borrowedXRSource = &source;
    TrackingPipeline pipeline(config);
    const auto live = pipeline.capture(-std::numeric_limits<double>::max());
    const auto* first = sampleOrFail(live, "extreme live sample not admitted");
    if (!first || !first->live) return false;
    source.status = OpenXRSampleStatus::TemporarilyUnavailable;
    DesktopInputState input;
    input.moveX = 1.0f;
    pipeline.setDesktopInput(input);
    const auto fallback = pipeline.capture(0.0);
    const auto* second = sampleOrFail(fallback, "extreme-gap desktop fallback rejected");
    if (!second || second->live || second->frame.frameIndex != 1 ||
        second->frame.headsetPose.position[0] != 0.0f || second->frame.appTimeSeconds != 0.0)
        return fail("extreme fallback gap invented movement or changed canonical time");
    const auto resumed = pipeline.capture(0.125);
    const auto* third = sampleOrFail(resumed, "ordinary desktop fallback did not recover");
    if (!third || third->frame.frameIndex != 2 ||
        std::fabs(third->frame.headsetPose.position[0] - 0.2f) > 1.0e-5f)
        return fail("desktop fallback failed to resume ordinary integration");
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const bool replayAdmissionOnly = argc == 3 &&
        std::string(argv[2]) == "--replay-admission-only";
    const bool decodedStorageOnly = argc == 3 &&
        std::string(argv[2]) == "--decoded-storage-only";
    if (argc > 3 || (argc == 3 && !replayAdmissionOnly && !decodedStorageOnly)) {
        fail("usage: tracking_pipeline_contract [output-dir [--replay-admission-only|--decoded-storage-only]]");
        return 1;
    }
    const std::filesystem::path outDir =
        argc > 1 ? std::filesystem::path(argv[1])
                 : std::filesystem::temp_directory_path() / "mdojo_tracking_pipeline_contract";
    std::filesystem::remove_all(outDir);
    std::filesystem::create_directories(outDir);

    if (decodedStorageOnly) return checkReplayDecodedBudgetConfiguration(outDir) ? 0 : 1;
    if (replayAdmissionOnly) return checkRejectedReplayStaysExclusive(outDir) ? 0 : 1;

    if (!checkStartupSourcePrecedence()) return 1;
    if (!checkLiveCaptureSourcePrecedence()) return 1;
    if (!checkTrackingFrameValidationIssues()) return 1;
    if (!checkSourceContinuity()) return 1;
    if (!checkBorrowedXrSourceUsesOneCanonicalPipeline()) return 1;
    if (!checkRejectedReplayStaysExclusive(outDir)) return 1;
    if (!checkReplayDecodedBudgetConfiguration(outDir)) return 1;
    if (!checkPlaybackFailureStaysExclusive(outDir)) return 1;
    if (!checkLateRecordingCannotStart(outDir)) return 1;
    if (!checkRejectedCaptureKeepsRecordingAdmissionOpen(outDir)) return 1;
    if (!checkAllSourcesStopAtRetirement(outDir)) return 1;
    if (!checkCalibrationAdmissionIsAtomic(outDir)) return 1;
    if (!checkAcquisitionResetWaitsForAdmission()) return 1;
    if (!checkFallbackInterruptsOnlyAfterAdmission(outDir)) return 1;
    if (!checkCalibrationCadenceRemainsInsideAdmission(outDir)) return 1;
    if (!checkDesktopCandidateRollback(outDir)) return 1;
    if (!checkSyntheticTimestampBoundaries()) return 1;
    if (!checkExtremeLiveToDesktopGap()) return 1;

    mdojo::TrackingPipeline pipeline;
    if (pipeline.xrLive()) {
        fail("XR should not be live when disabled");
        return 1;
    }
    if (!checkStartupSource(pipeline, mdojo::TrackingStartupSource::MockSaber,
                            "mock-saber")) return 1;
    if (!pipeline.beginRecording(outDir.string()).started()) {
        fail("pipeline recording did not start");
        return 1;
    }
    if (pipeline.beginRecording((outDir / "duplicate-start").string()).status !=
        mdojo::TrackingPipeline::RecordingStartStatus::AlreadyAttempted) {
        fail("duplicate recording start did not report an explicit terminal status");
        return 1;
    }

    for (int i = 0; i < 6; ++i) {
        const double t = static_cast<double>(i) / 60.0;
        const mdojo::TrackingPipeline::CaptureResult result = pipeline.capture(t);
        const auto* capture = sampleOrFail(result, "mock pipeline did not yield a sample");
        if (!capture) return 1;
        if (capture->live) {
            fail("disabled-XR capture should be mock");
            return 1;
        }
        if (capture->frame.frameIndex != static_cast<std::uint64_t>(i)) {
            fail("pipeline frame index was not contiguous");
            return 1;
        }
        if (std::fabs(capture->simulationTimeSeconds - t) > 1.0e-9) {
            fail("mock pipeline simulation time did not match app time");
            return 1;
        }
        if (capture->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
            capture->frame.rightControllerTracked != 1) {
            fail("pipeline did not preserve mock tracking truth");
            return 1;
        }
    }

    const mdojo::RecordingFinalization& completedRecording = pipeline.shutdown();
    if (!completedRecording.completed()) {
        fail("healthy mock recording reported shutdown failure");
        return 1;
    }
    if (completedRecording.failureStage != mdojo::RecordingFailureStage::None) {
        fail("healthy mock recording reported a failure stage");
        return 1;
    }
    if (pipeline.liveTrackedFrames() != 0) {
        fail("mock-only pipeline reported live XR frames");
        return 1;
    }
    if (pipeline.recordingFailed()) {
        fail("healthy mock recording reported failure");
        return 1;
    }
    if (completedRecording.completedPath.empty() ||
        completedRecording.completedSessionId == 0 ||
        completedRecording.framesWritten != 6 ||
        !std::filesystem::exists(std::string(completedRecording.completedPath))) {
        fail("healthy recording did not publish a completed path");
        return 1;
    }
    if (&completedRecording != &pipeline.shutdown()) {
        fail("recording finalization was not stable across repeated shutdown");
        return 1;
    }

    // A started recorder that receives no frame fails during finalization,
    // rather than publishing a misleading header-only session artifact.
    mdojo::TrackingPipeline emptyRecordingPipeline;
    if (!emptyRecordingPipeline.beginRecording((outDir / "empty-recording").string()).started()) {
        fail("empty-recording pipeline did not start");
        return 1;
    }
    const auto& emptyRecording = emptyRecordingPipeline.shutdown();
    if (emptyRecording.status != mdojo::RecordingFinalizationStatus::Failed ||
        emptyRecording.failureStage != mdojo::RecordingFailureStage::Finalize) {
        fail("empty recording did not preserve finalization failure stage");
        return 1;
    }

    // Invalid source time must fail before it can allocate a canonical index,
    // reach the recorder, or alter the admitted-time baseline. The following
    // valid sample proves the rejected attempts did not consume frame index 1.
    mdojo::TrackingPipeline timeAdmissionPipeline;
    if (!timeAdmissionPipeline.beginRecording((outDir / "time-admission").string()).started()) {
        fail("time-admission recording did not start");
        return 1;
    }
    const auto firstTimeAdmission = timeAdmissionPipeline.capture(1.0);
    const auto* firstTimeSample = sampleOrFail(firstTimeAdmission,
                                                "time-admission first sample missing");
    if (!firstTimeSample || firstTimeSample->frame.frameIndex != 0) return 1;
    const auto nanTimeAdmission = timeAdmissionPipeline.capture(
        std::numeric_limits<double>::quiet_NaN());
    const auto* nanTimeFailure = failureOrFail(nanTimeAdmission,
                                               "non-finite source time yielded a frame");
    if (!nanTimeFailure || nanTimeFailure->reason !=
            mdojo::TrackingPipeline::CaptureFailureReason::InvalidCaptureTime ||
        std::strcmp(mdojo::TrackingPipeline::captureFailureReasonName(
                        nanTimeFailure->reason), "invalid-capture-time") != 0 ||
        mdojo::TrackingPipeline::captureFailureDetailName(*nanTimeFailure) != nullptr) {
        fail("non-finite source time used the wrong failure reason");
        return 1;
    }
    const auto infiniteTimeAdmission = timeAdmissionPipeline.capture(
        std::numeric_limits<double>::infinity());
    const auto* infiniteTimeFailure = failureOrFail(infiniteTimeAdmission,
                                                    "infinite source time yielded a frame");
    if (!infiniteTimeFailure || infiniteTimeFailure->reason !=
            mdojo::TrackingPipeline::CaptureFailureReason::InvalidCaptureTime) {
        fail("infinite source time used the wrong failure reason");
        return 1;
    }
    const auto backwardTimeAdmission = timeAdmissionPipeline.capture(0.5);
    const auto* backwardTimeFailure = failureOrFail(backwardTimeAdmission,
                                                    "backward source time yielded a frame");
    if (!backwardTimeFailure || backwardTimeFailure->reason !=
            mdojo::TrackingPipeline::CaptureFailureReason::InvalidCaptureTime) {
        fail("backward source time used the wrong failure reason");
        return 1;
    }
    const auto recoveredTimeAdmission = timeAdmissionPipeline.capture(2.0);
    const auto* recoveredTimeSample = sampleOrFail(recoveredTimeAdmission,
                                                    "valid source time did not recover");
    if (!recoveredTimeSample || recoveredTimeSample->frame.frameIndex != 1) {
        fail("rejected source time advanced the canonical frame index");
        return 1;
    }
    const auto& timeAdmissionRecording = timeAdmissionPipeline.shutdown();
    if (!timeAdmissionRecording.completed() || timeAdmissionRecording.framesWritten != 2) {
        fail("rejected source time reached the recorder");
        return 1;
    }

    // Source values use the exact same admission boundary as persisted
    // recordings. A malformed desktop aim must not enter gameplay/recording,
    // consume index zero, or poison the admitted-time baseline; a valid input
    // at the same source time must recover cleanly.
    mdojo::TrackingPipelineConfig invalidSampleConfig;
    invalidSampleConfig.basicGame = true;
    mdojo::TrackingPipeline invalidSamplePipeline(invalidSampleConfig);
    if (!invalidSamplePipeline.beginRecording((outDir / "invalid-sample").string()).started()) {
        fail("invalid-sample recording did not start");
        return 1;
    }
    mdojo::DesktopInputState malformedInput;
    malformedInput.aimX = std::numeric_limits<float>::quiet_NaN();
    invalidSamplePipeline.setDesktopInput(malformedInput);
    const auto malformedCapture = invalidSamplePipeline.capture(1.0);
    const auto* malformedFailure = failureOrFail(malformedCapture,
                                                 "non-finite source sample yielded a frame");
    if (!malformedFailure || malformedFailure->reason !=
            mdojo::TrackingPipeline::CaptureFailureReason::InvalidTrackingSample ||
        std::strcmp(mdojo::TrackingPipeline::captureFailureReasonName(
                        malformedFailure->reason), "invalid-tracking-sample") != 0 ||
        malformedFailure->validationIssue !=
            mdojo::TrackingFrameValidationIssue::NonFiniteValue ||
        std::strcmp(mdojo::TrackingPipeline::captureFailureDetailName(*malformedFailure),
                    "non-finite tracking value") != 0) {
        fail("non-finite source sample used the wrong failure reason");
        return 1;
    }
    invalidSamplePipeline.setDesktopInput({});
    const auto recoveredSampleCapture = invalidSamplePipeline.capture(1.0);
    const auto* recoveredSample = sampleOrFail(recoveredSampleCapture,
                                               "valid source sample did not recover");
    if (!recoveredSample || recoveredSample->frame.frameIndex != 0) {
        fail("rejected source sample advanced the canonical frame index");
        return 1;
    }
    const auto& invalidSampleRecording = invalidSamplePipeline.shutdown();
    if (!invalidSampleRecording.completed() || invalidSampleRecording.framesWritten != 1) {
        fail("rejected source sample reached the recorder");
        return 1;
    }

    // The guard-drill profile is still recorder truth through the exact same
    // pipeline; only its deterministic mock source changes. t=3 lands in the
    // profile's raised half of its six-second cycle.
    mdojo::TrackingPipelineConfig guardDrillConfig;
    guardDrillConfig.mockGuardDrill = true;
    mdojo::TrackingPipeline guardDrill(guardDrillConfig);
    if (!checkStartupSource(guardDrill, mdojo::TrackingStartupSource::MockGuard,
                            "mock-guard")) return 1;
    const auto guardResult = guardDrill.capture(3.0);
    const auto* guardCapture = sampleOrFail(guardResult, "guard drill did not yield a sample");
    if (!guardCapture) return 1;
    if (guardCapture->live ||
        guardCapture->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockGuardDrill) ||
        guardCapture->frame.leftControllerTracked != 1 ||
        guardCapture->frame.leftControllerPose.position[1] -
            guardCapture->frame.headsetPose.position[1] < -0.55f) {
        fail("guard-drill pipeline did not select the raised mock off-hand pose");
        return 1;
    }
    if (guardDrill.shutdown().status !=
        mdojo::RecordingFinalizationStatus::NotAttempted) {
        fail("guard-drill pipeline unexpectedly reported a recording result");
        return 1;
    }

    // Controller-only mock loss must exercise the same recorder/tracking
    // truth boundary without changing source provenance or head validity.
    mdojo::TrackingPipelineConfig dropoutConfig;
    dropoutConfig.mockControllerDropout = true;
    mdojo::TrackingPipeline dropoutPipeline(dropoutConfig);
    const auto dropoutResult = dropoutPipeline.capture(6.25);
    const auto* dropoutCapture = sampleOrFail(dropoutResult, "dropout pipeline did not yield a sample");
    if (!dropoutCapture) return 1;
    if (dropoutCapture->live ||
        dropoutCapture->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
        dropoutCapture->frame.headsetTracked != 1 ||
        dropoutCapture->frame.leftControllerTracked != 0 ||
        dropoutCapture->frame.rightControllerTracked != 0) {
        fail("mock controller dropout did not preserve controller-only loss truth");
        return 1;
    }
    const auto recoveredResult = dropoutPipeline.capture(6.80);
    const auto* recoveredCapture = sampleOrFail(recoveredResult, "recovery pipeline did not yield a sample");
    if (!recoveredCapture) return 1;
    if (recoveredCapture->frame.leftControllerTracked != 1 ||
        recoveredCapture->frame.rightControllerTracked != 1) {
        fail("mock controller dropout did not recover on the deterministic schedule");
        return 1;
    }
    if (dropoutPipeline.shutdown().status !=
        mdojo::RecordingFinalizationStatus::NotAttempted) {
        fail("mock controller dropout pipeline unexpectedly reported a recording result");
        return 1;
    }

    // Headset-only mock loss follows a different deterministic interval. The
    // recorded frame retains its authored pose/source while the validity bit
    // makes head-dependent consumers pause instead of trusting those bytes.
    mdojo::TrackingPipelineConfig headsetDropoutConfig;
    headsetDropoutConfig.mockHeadsetDropout = true;
    mdojo::TrackingPipeline headsetDropoutPipeline(headsetDropoutConfig);
    if (!headsetDropoutPipeline.beginRecording((outDir / "headset-dropout").string()).started()) {
        fail("mock headset-dropout recording did not start");
        return 1;
    }
    const auto headsetDropoutResult = headsetDropoutPipeline.capture(2.25);
    const auto* headsetDropoutCapture = sampleOrFail(
        headsetDropoutResult, "headset dropout pipeline did not yield a sample");
    if (!headsetDropoutCapture) return 1;
    if (headsetDropoutCapture->live ||
        headsetDropoutCapture->frame.sourceKind !=
            static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
        headsetDropoutCapture->frame.headsetTracked != 0 ||
        headsetDropoutCapture->frame.leftControllerTracked != 1 ||
        headsetDropoutCapture->frame.rightControllerTracked != 1 ||
        std::fabs(headsetDropoutCapture->frame.headsetPose.position[1] - 1.70f) > 1.0e-5f) {
        fail("mock headset dropout did not preserve headset-only loss truth");
        return 1;
    }
    const auto headsetRecoveredResult = headsetDropoutPipeline.capture(2.80);
    const auto* headsetRecoveredCapture = sampleOrFail(
        headsetRecoveredResult, "headset recovery pipeline did not yield a sample");
    if (!headsetRecoveredCapture) return 1;
    if (headsetRecoveredCapture->frame.headsetTracked != 1) {
        fail("mock headset dropout did not recover on the deterministic schedule");
        return 1;
    }
    const mdojo::RecordingFinalization& headsetDropoutRecordingResult =
        headsetDropoutPipeline.shutdown();
    if (!headsetDropoutRecordingResult.completed()) {
        fail("mock headset dropout pipeline shutdown reported failure");
        return 1;
    }
    const std::string headsetDropoutPath(headsetDropoutRecordingResult.completedPath);
    const mdojo::BinarySessionReadResult headsetDropoutRecording =
        mdojo::readBinarySessionFrames(headsetDropoutPath);
    if (!headsetDropoutRecording.ok || headsetDropoutRecording.frames.size() != 2) {
        fail("mock headset-dropout recording was not readable as two verified frames");
        return 1;
    }
    const mdojo::TrackingFrame& recordedDropout = headsetDropoutRecording.frames[0];
    const mdojo::TrackingFrame& recordedRecovery = headsetDropoutRecording.frames[1];
    if (recordedDropout.headsetTracked != 0 ||
        recordedDropout.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
        std::fabs(recordedDropout.headsetPose.position[1] - 1.70f) > 1.0e-5f ||
        recordedRecovery.headsetTracked != 1) {
        fail("recorded headset-dropout evidence did not preserve validity, pose, or recovery");
        return 1;
    }

    // Replay consumes persisted recorder truth. Supplying the same fault flag
    // directly to this lower-level config must not inject a second dropout:
    // the replay branch wins source selection and exposes exactly the two
    // captured validity states.
    mdojo::TrackingPipelineConfig replayDropoutConfig;
    replayDropoutConfig.replayPath = headsetDropoutPath;
    replayDropoutConfig.replayOnce = true;
    replayDropoutConfig.mockHeadsetDropout = true;
    mdojo::TrackingPipeline replayDropoutPipeline(replayDropoutConfig);
    if (!replayDropoutPipeline.replaying()) {
        fail("headset-dropout recording could not initialize replay");
        return 1;
    }
    const auto replayedDropoutResult = replayDropoutPipeline.capture(100.0);
    const auto replayedRecoveryResult = replayDropoutPipeline.capture(101.0);
    const auto* replayedDropout = sampleOrFail(
        replayedDropoutResult, "replayed dropout did not yield a sample");
    const auto* replayedRecovery = sampleOrFail(
        replayedRecoveryResult, "replayed recovery did not yield a sample");
    if (!replayedDropout || !replayedRecovery) return 1;
    if (replayedDropout->live || replayedDropout->frame.headsetTracked != 0 ||
        replayedDropout->frame.sourceKind != recordedDropout.sourceKind ||
        std::fabs(replayedDropout->frame.headsetPose.position[1] - 1.70f) > 1.0e-5f ||
        replayedRecovery->frame.headsetTracked != 1 ||
        !replayedRecovery->endAfterSample.has_value()) {
        fail("replay did not preserve recorded headset-dropout truth exactly");
        return 1;
    }
    const auto replayEnd = replayDropoutPipeline.capture(102.0);
    if (!std::holds_alternative<mdojo::TrackingPipeline::TrackingEnd>(replayEnd)) {
        fail("one-shot replay did not end after its final recovery sample");
        return 1;
    }
    if (replayDropoutPipeline.shutdown().status !=
        mdojo::RecordingFinalizationStatus::NotAttempted) {
        fail("headset-dropout replay pipeline shutdown reported failure");
        return 1;
    }

    mdojo::TrackingPipelineConfig desktopConfig;
    desktopConfig.basicGame = true;
    mdojo::TrackingPipeline desktopPipeline(desktopConfig);
    if (!checkStartupSource(desktopPipeline, mdojo::TrackingStartupSource::Desktop,
                            "desktop")) return 1;
    const auto desktopResult = desktopPipeline.capture(0.0);
    const auto* desktopCapture = sampleOrFail(desktopResult, "desktop pipeline did not yield a sample");
    if (!desktopCapture) return 1;
    if (desktopCapture->live ||
        desktopCapture->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::Desktop)) {
        fail("desktop pipeline was not persisted as desktop provenance");
        return 1;
    }
    if (desktopPipeline.shutdown().status !=
        mdojo::RecordingFinalizationStatus::NotAttempted) {
        fail("desktop pipeline shutdown reported failure");
        return 1;
    }

    // Fault injection belongs only to scripted mock fallback. Desktop input
    // remains its own source even when a mock policy was requested.
    mdojo::TrackingPipelineConfig desktopFaultConfig;
    desktopFaultConfig.basicGame = true;
    desktopFaultConfig.mockHeadsetDropout = true;
    mdojo::TrackingPipeline desktopFaultPipeline(desktopFaultConfig);
    const auto desktopFaultResult = desktopFaultPipeline.capture(2.25);
    const auto* desktopFaultCapture = sampleOrFail(
        desktopFaultResult, "desktop fault-policy pipeline did not yield a sample");
    if (!desktopFaultCapture) return 1;
    if (desktopFaultCapture->frame.sourceKind !=
            static_cast<uint8_t>(mdojo::TrackingSourceKind::Desktop) ||
        desktopFaultCapture->frame.headsetTracked != 1) {
        fail("mock headset dropout leaked into desktop tracking source");
        return 1;
    }
    if (desktopFaultPipeline.shutdown().status !=
        mdojo::RecordingFinalizationStatus::NotAttempted) {
        fail("desktop fault-policy pipeline shutdown reported failure");
        return 1;
    }

    // A regular file cannot be used as the requested session directory.
    // This validates the pipeline's failure propagation without relying on
    // host permissions or a full filesystem.
    const std::filesystem::path blocked = outDir / "not-a-directory";
    {
        std::FILE* marker = std::fopen(blocked.c_str(), "wb");
        if (!marker) {
            fail("could not create blocked recording marker");
            return 1;
        }
        std::fclose(marker);
    }
    mdojo::TrackingPipeline failedPipeline;
    if (!checkStartupSource(failedPipeline, mdojo::TrackingStartupSource::MockSaber,
                            "mock-saber")) return 1;
    if (failedPipeline.beginRecording(blocked.string()).status !=
        mdojo::TrackingPipeline::RecordingStartStatus::WriterUnavailable) {
        fail("blocked recording directory unexpectedly started");
        return 1;
    }
    if (failedPipeline.beginRecording(outDir.string()).status !=
        mdojo::TrackingPipeline::RecordingStartStatus::AlreadyAttempted) {
        fail("failed recording start was retried into a partial later stream");
        return 1;
    }
    const auto failedResult = failedPipeline.capture(0.0);
    const auto* failedCapture = sampleOrFail(
        failedResult, "capture did not remain available after recording failure");
    if (!failedCapture) return 1;
    if (failedCapture->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber)) {
        fail("capture did not remain available after recording failure");
        return 1;
    }
    if (failedPipeline.beginRecording((outDir / "retry-after-failed-capture").string()).status !=
        mdojo::TrackingPipeline::RecordingStartStatus::AlreadyAttempted ||
        std::filesystem::exists(outDir / "retry-after-failed-capture")) {
        fail("accepted capture hid a prior failed writer attempt");
        return 1;
    }
    const mdojo::RecordingFinalization& failedRecording =
        failedPipeline.shutdown();
    if (!failedRecording.failed()) {
        fail("failed recording reported healthy shutdown");
        return 1;
    }
    if (failedRecording.failureStage != mdojo::RecordingFailureStage::Start) {
        fail("failed recording start did not preserve its failure stage");
        return 1;
    }
    if (!failedPipeline.recordingFailed()) {
        fail("failed recording was not exposed by the pipeline");
        return 1;
    }
    if (!failedRecording.completedPath.empty() || failedRecording.completedSessionId != 0) {
        fail("failed recording published a sidecar-eligible path");
        return 1;
    }
    if (failedPipeline.beginRecording(outDir.string()).status !=
        mdojo::TrackingPipeline::RecordingStartStatus::PipelineRetired) {
        fail("retired pipeline allowed a new recording attempt");
        return 1;
    }

    // Automated Quest input uses ordinary canonical mock admission, never live
    // provenance, while exercising the same side-target collision authority.
    for (auto view : {mdojo::QuestDiagnosticView::Legacy, mdojo::QuestDiagnosticView::Front,
            mdojo::QuestDiagnosticView::Rear, mdojo::QuestDiagnosticView::Left, mdojo::QuestDiagnosticView::Right}) {
        mdojo::AppOptions options;
        options.questAutomatedTest = true;
        options.questDiagnosticView = view;
        const auto automaticConfig = mdojo::resolveTrackingPipelineConfig(options);
        mdojo::TrackingPipeline automatic(automaticConfig);
        mdojo::TrackingPipeline repeat(automaticConfig);
        mdojo::SimpleDojoMode game;
        for (int i = 0; i < 1200; ++i) {
            const double time = static_cast<double>(i) / 72.0;
            auto a = automatic.capture(time);
            auto b = repeat.capture(time);
            const auto* frame = sampleOrFail(a, "automatic source failed");
            const auto* again = sampleOrFail(b, "repeat automatic source failed");
            if (!frame || !again || frame->live ||
                frame->frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
                frame->frame.rightControllerTracked != 1 ||
                frame->frame.rightControllerPose.position[0] != again->frame.rightControllerPose.position[0]) {
                fail("automated device source must be deterministic canonical mock, with no live input");
                return 1;
            }
            game.update(time, 1.0f / 72.0f, i == 0 ? 0.0f : 1.0f / 72.0f, frame->frame);
            if (view != mdojo::QuestDiagnosticView::Legacy) {
                // The room consumes this same Basic anchor. Starting a case at
                // its final yaw would rotate room and camera together, faking
                // sector coverage while still passing camera/score checks.
                const auto anchor = game.basicPlayer().worldFromAuthored;
                for (int column = 0; column < 4; ++column) {
                    for (int row = 0; row < 4; ++row) {
                        if (std::abs(anchor[column][row] - (column == row ? 1.f : 0.f)) > 1e-6f) {
                            fail("diagnostic camera rotated its room/encounter anchor"); return 1;
                        }
                    }
                }
                const float expectedYaw = time < 1.0 ? 0.f : *automaticConfig.mockQuestHeadYaw;
                if (std::abs(frame->frame.headsetPose.orientation[1] - std::sin(expectedYaw * .5f)) > 1e-6f ||
                    std::abs(frame->frame.headsetPose.orientation[3] - std::cos(expectedYaw * .5f)) > 1e-6f) {
                    fail("fixed view did not retain neutral startup and measured head yaw"); return 1;
                }
            }
        }
        std::printf("Quest diagnostic yaw %.6f: score %u\n", automaticConfig.mockQuestHeadYaw.value_or(-10.f), game.score());
        if (game.score() < 4 || game.practiceTargets().size() != 2) {
            fail("automated device route must exercise real paired target cuts");
            return 1;
        }
    }
    std::printf("tracking pipeline contract ok\n");
    return 0;
}
