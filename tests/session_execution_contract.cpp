// Contract: app/SessionExecution — one host request either produces no domain
// step (typed end/failure) or atomically admits one canonical sample, applies
// continuity policy, and completes exactly one SessionRuntime step.

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <variant>

#include "app/SessionExecution.h"
#include "app/SessionHostStep.h"
#include "persistence/BinarySessionReader.h"
#include "support/ReplayClockFixtures.h"
#include "support/SessionFailureFixtures.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

class ProbeGame final : public mdojo::GameSystem {
public:
    const mdojo::Target* practiceTarget() const override { return nullptr; }
    mdojo::HudModel hud() const override {
        mdojo::HudModel model{};
        model.score = static_cast<std::uint32_t>(ticks);
        return model;
    }

    mdojo::SessionSummary summary() const override {
        mdojo::SessionSummary summary{};
        std::strcpy(summary.mode, "basic");
        summary.deflections = static_cast<std::uint32_t>(ticks);
        return summary;
    }

    int ticks = 0;
    int continuityBreaks = 0;
    int ticksAtLastBreak = -1;
    mdojo::KinematicContinuityBreak lastBreak = mdojo::KinematicContinuityBreak::SourceSegment;

    bool saberSweepValid() const { return m_saber.sweepValid(); }
    float sweptPointDistance(const glm::vec3& point) const { return m_saber.sweptPointDistance(point); }
    bool impactMotionAvailable() const { return m_saber.impactMotion().available(); }

private:
    void onKinematicContinuityBreak(mdojo::KinematicContinuityBreak reason) override {
        ++continuityBreaks;
        ticksAtLastBreak = ticks;
        lastBreak = reason;
    }

    void tick(double, float, const mdojo::TrackingFrame&) override { ++ticks; }
};

bool checkAuthoritativeStepBoundary() {
    mdojo::TrackingPipeline tracking;
    auto game = std::make_unique<ProbeGame>();
    ProbeGame* const probe = game.get();
    mdojo::SessionRuntime session(std::move(game));
    mdojo::SessionExecution execution(tracking, session);

    const auto first = execution.advance(10.0);
    const auto* firstStep = std::get_if<mdojo::SessionExecution::CompletedStep>(&first);
    if (firstStep == nullptr || execution.completedSteps() != 1 || probe->ticks != 1 ||
        firstStep->completedStepCount != 1 || firstStep->recordingFailedAfterCapture ||
        firstStep->session.snapshot.combat.frames != 1 ||
        firstStep->transition.reanchorKinematicHistory ||
        execution.sourceContinuity().transitions() != 0 ||
        execution.sourceContinuity().mixed()) {
        return fail("first admitted source sample did not complete exactly one domain step");
    }

    // A backward source timestamp is rejected inside tracking. SessionExecution
    // must not turn that failure into a repeated/cached gameplay step.
    const auto rejected = execution.advance(9.0);
    const auto* failure = std::get_if<mdojo::TrackingPipeline::TrackingFailure>(&rejected);
    if (failure == nullptr ||
        failure->reason != mdojo::TrackingPipeline::CaptureFailureReason::InvalidCaptureTime ||
        execution.completedSteps() != 1 || probe->ticks != 1) {
        return fail("tracking failure leaked into domain execution");
    }

    const auto second = execution.advance(10.05);
    const auto* secondStep = std::get_if<mdojo::SessionExecution::CompletedStep>(&second);
    if (secondStep == nullptr || execution.completedSteps() != 2 || probe->ticks != 2 ||
        secondStep->completedStepCount != 2 || secondStep->recordingFailedAfterCapture ||
        secondStep->session.snapshot.combat.frames != 2 ||
        secondStep->session.view.hud.score != 2 ||
        execution.sourceContinuity().transitions() != 0) {
        return fail("second admitted sample did not preserve exactly-once execution");
    }

    (void)tracking.shutdown();
    return true;
}

bool clockCommitted(const mdojo::RunStepClock& clock,
                    const mdojo::RunStepClockSample& accepted) {
    const auto next = clock.sample();
    return next.hasPreviousAccepted && next.secondsSincePreviousAccepted ==
        std::max(0.0, next.sourceTimeSeconds - accepted.sourceTimeSeconds);
}

bool checkHostAdmissionReceipt() {
    mdojo::TrackingPipeline tracking;
    auto game = std::make_unique<ProbeGame>();
    ProbeGame* const probe = game.get();
    mdojo::SessionRuntime session(std::move(game));
    mdojo::SessionExecution execution(tracking, session);
    mdojo::RunStepClock clock;
    mdojo::SessionRunResult result(0);
    int failures = 0, ends = 0;
    auto failed = [&](const mdojo::TrackingPipeline::TrackingFailure&) { ++failures; };
    auto ended = [&](const mdojo::TrackingPipeline::TrackingEnd&) { ++ends; };

    const auto first = mdojo::admitHostStep(execution, clock, result, std::nullopt, failed, ended);
    if (!first || first->clockSample.hasPreviousAccepted ||
        first->completed.capture.simulationTimeSeconds != first->clockSample.sourceTimeSeconds ||
        first->completed.completedStepCount != 1 || probe->ticks != 1 ||
        result.acceptedStepCadenceStats.frames() != 0 || !clockCommitted(clock, first->clockSample)) {
        return fail("host receipt must retain the first offered/committed clock and one domain step");
    }

    // Quest automation offers fixed synthetic source time; diagnostics still
    // use the process-local host sample, not the synthetic timeline delta.
    const auto second = mdojo::admitHostStep(execution, clock, result, 42.0, failed, ended);
    if (!second || !second->clockSample.hasPreviousAccepted ||
        second->clockSample.secondsSincePreviousAccepted !=
            second->clockSample.sourceTimeSeconds - first->clockSample.sourceTimeSeconds ||
        second->completed.capture.simulationTimeSeconds != 42.0 ||
        second->completed.completedStepCount != 2 || probe->ticks != 2 ||
        result.acceptedStepCadenceStats.frames() != 1 ||
        result.acceptedStepCadenceStats.averageMs() !=
            1000.0 * second->clockSample.secondsSincePreviousAccepted ||
        !clockCommitted(clock, second->clockSample) || failures != 0 || ends != 0) {
        return fail("source override must preserve exact host cadence and completed-step identity");
    }

    const auto rejected = mdojo::admitHostStep(execution, clock, result, 41.0, failed, ended);
    if (rejected || failures != 1 || ends != 0 || !result.hostFailure ||
        result.terminationReason != mdojo::SessionTerminationReason::HostFailure ||
        probe->ticks != 2 || execution.completedSteps() != 2 ||
        result.acceptedStepCadenceStats.frames() != 1 || !clockCommitted(clock, second->clockSample)) {
        return fail("rejected host offer must produce no receipt, domain tick or clock/cadence commit");
    }
    (void)tracking.shutdown();
    return true;
}

bool checkReplayEndDoesNotCommitHostClock() {
    const auto recording = std::filesystem::path(__FILE__).parent_path() /
                           "fixtures/golden_tracking.mdojoxr";
    mdojo::TrackingPipeline tracking({.replayPath = recording.string(), .replayOnce = true});
    auto game = std::make_unique<ProbeGame>();
    ProbeGame* const probe = game.get();
    mdojo::SessionRuntime session(std::move(game));
    mdojo::SessionExecution execution(tracking, session);
    mdojo::RunStepClock clock;
    mdojo::SessionRunResult result(0);
    int failures = 0, ends = 0;
    auto failed = [&](const mdojo::TrackingPipeline::TrackingFailure&) { ++failures; };
    auto ended = [&](const mdojo::TrackingPipeline::TrackingEnd&) { ++ends; };
    mdojo::RunStepClockSample lastAccepted;
    bool finalSample = false;
    bool exhausted = false;
    for (unsigned attempt = 0; attempt < 2048; ++attempt) {
        const auto admitted = mdojo::admitHostStep(execution, clock, result, std::nullopt, failed, ended);
        if (!admitted) {
            exhausted = true;
            break;
        }
        lastAccepted = admitted->clockSample;
        finalSample = admitted->completed.capture.endAfterSample.has_value();
        if (!clockCommitted(clock, lastAccepted) ||
            admitted->completed.completedStepCount != static_cast<unsigned>(probe->ticks))
            return fail("replayed real sample must publish one coherent host/domain receipt");
    }
    const auto completed = execution.completedSteps();
    if (!exhausted || !finalSample || completed == 0 || ends != 1 || failures != 0 ||
        result.hostFailure || result.terminationReason != mdojo::SessionTerminationReason::ReplayComplete ||
        result.acceptedStepCadenceStats.frames() != completed - 1 ||
        !clockCommitted(clock, lastAccepted)) {
        return fail("final replay sample must complete once; bare EOF cannot commit host cadence");
    }
    const auto again = mdojo::admitHostStep(execution, clock, result, std::nullopt, failed, ended);
    if (again || ends != 2 || failures != 0 || execution.completedSteps() != completed ||
        probe->ticks != static_cast<int>(completed) ||
        result.acceptedStepCadenceStats.frames() != completed - 1 ||
        !clockCommitted(clock, lastAccepted)) {
        return fail("repeated EOF cannot fabricate a receipt or move the accepted clock origin");
    }
    (void)tracking.shutdown();
    return true;
}

bool checkReplayFaultDoesNotCommitHostClock(const std::filesystem::path& outDir) {
    for (const auto& fixture : replay_clock_fixture::cases()) {
        const std::string path = replay_clock_fixture::write(outDir / fixture.name, fixture.sourceTimes);
        if (path.empty()) return fail("could not write replay-host failure fixture");
        const std::string original = replay_clock_fixture::bytes(path);
        mdojo::TrackingPipeline tracking({.replayPath = path});
        auto game = std::make_unique<ProbeGame>();
        ProbeGame* const probe = game.get();
        mdojo::SessionRuntime session(std::move(game));
        mdojo::SessionExecution execution(tracking, session);
        mdojo::RunStepClock clock;
        mdojo::SessionRunResult result(0);
        int failures = 0, ends = 0;
        bool correctFailure = true;
        const bool expectedLoaded = !fixture.acceptedTimes.empty();
        auto failed = [&](const mdojo::TrackingPipeline::TrackingFailure& failure) {
            ++failures;
            correctFailure = correctFailure && failure.replayFailure == fixture.failure &&
                failure.reason == (expectedLoaded
                    ? mdojo::TrackingPipeline::CaptureFailureReason::ReplayPlaybackFailed
                    : mdojo::TrackingPipeline::CaptureFailureReason::ReplayUnavailable);
        };
        auto ended = [&](const mdojo::TrackingPipeline::TrackingEnd&) { ++ends; };
        mdojo::RunStepClockSample lastAccepted;
        for (std::size_t i = 0; i < fixture.acceptedTimes.size(); ++i) {
            const auto admitted = mdojo::admitHostStep(execution, clock, result, std::nullopt, failed, ended);
            if (!admitted || admitted->completed.capture.simulationTimeSeconds != fixture.acceptedTimes[i] ||
                admitted->completed.completedStepCount != i + 1 ||
                probe->ticks != static_cast<int>(i + 1) ||
                !clockCommitted(clock, admitted->clockSample)) {
                return fail("valid replay instant did not complete one coherent host step");
            }
            lastAccepted = admitted->clockSample;
        }
        const auto steps = execution.completedSteps();
        const auto cadence = result.acceptedStepCadenceStats.frames();
        const auto timing = session.timing();
        const auto snapshot = session.finalSnapshot();
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            const auto admitted = mdojo::admitHostStep(execution, clock, result, std::nullopt, failed, ended);
            if (admitted || failures != static_cast<int>(attempt + 1) || !correctFailure || ends != 0 ||
                !result.hostFailure || result.terminationReason != mdojo::SessionTerminationReason::HostFailure ||
                result.firstOperationalFailure.stage != mdojo::OperationalFailureStage::TrackingCapture ||
                std::strcmp(result.firstOperationalFailure.message.data(),
                            expectedLoaded ? "replay-playback-failed" : "replay-unavailable") != 0 ||
                std::strcmp(result.firstOperationalFailure.detail.data(),
                            mdojo::replayPlaybackFailureName(fixture.failure)) != 0 ||
                execution.completedSteps() != steps || probe->ticks != static_cast<int>(steps) ||
                result.acceptedStepCadenceStats.frames() != cadence ||
                (expectedLoaded ? !clockCommitted(clock, lastAccepted) : clock.sample().hasPreviousAccepted) ||
                session.timing().sourceElapsedSeconds != timing.sourceElapsedSeconds ||
                session.timing().rulesElapsedSeconds != timing.rulesElapsedSeconds ||
                session.timing().skippedSourceSeconds != timing.skippedSourceSeconds ||
                session.finalSnapshot().combat.frames != snapshot.combat.frames ||
                session.finalSnapshot().movement.frames != snapshot.movement.frames ||
                execution.sourceContinuity().transitions() != 0 || execution.sourceContinuity().mixed()) {
                std::fprintf(stderr, "replay-host fixture: %s\n", fixture.name);
                return fail("replay fault became EOF, changed first cause or committed a host/domain step");
            }
        }
        if (tracking.shutdown().status != mdojo::RecordingFinalizationStatus::NotAttempted ||
            replay_clock_fixture::bytes(path) != original) {
            return fail("faulted host replay changed originating recording evidence");
        }
    }
    return true;
}

bool checkReplayWrapPreservesNavigationAndContact(const std::filesystem::path& outDir) {
    // Authored LiveXR provenance enables the real navigation policy during
    // replay; this fixture is synthetic evidence, not a live-XR acceptance run.
    std::array<mdojo::TrackingFrame, 4> frames{};
    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config config;
    config.outputDirectory = (outDir / "wrap-continuity").string();
    config.maxFramesPerChunk = 2;
    if (!writer.beginSession(config)) return fail("could not start turning replay fixture");
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto& frame = frames[i];
        frame.frameIndex = i;
        frame.appTimeSeconds = 10.0 + static_cast<double>(i) * 0.02;
        frame.sourceTimestampNs = static_cast<std::int64_t>(i + 1) * 20'000'000;
        frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::LiveXR);
        frame.headsetTracked = frame.rightControllerTracked = 1;
        frame.headsetPose.position[1] = 1.7f;
        frame.rightControllerPose.position[0] = -0.15f + static_cast<float>(i) * 0.1f;
        frame.rightControllerPose.position[1] = 1.25f;
        // Turn before the last pose, and offer a held stick at the wrap. The
        // following pose has no turn so continuous contact can resume normally.
        frame.rightController.thumbstickX = (i == 0 || i == 2) ? 1.0f : 0.0f;
        if (!writer.pushFrame(frame)) return fail("could not write turning replay fixture");
    }
    const std::string path = writer.filePath();
    if (!writer.endSession()) return fail("could not close turning replay fixture");
    const std::string original = replay_clock_fixture::bytes(path);
    if (original.empty()) return fail("turning replay fixture has no readable evidence");
    mdojo::TrackingPipeline tracking({.replayPath = path});
    const auto identity = tracking.replayIdentity();
    if (!tracking.replaying() || !identity.valid()) return fail("turning replay was not admitted");
    auto game = std::make_unique<ProbeGame>();
    ProbeGame* const probe = game.get();
    mdojo::SessionRuntime session(std::move(game));
    mdojo::SessionExecution execution(tracking, session);

    for (unsigned i = 0; i < 10; ++i) {
        const unsigned index = i % frames.size();
        const bool wrap = i != 0 && index == 0;
        const auto navigation = probe->worldFromTracking();
        const auto previousBlade = probe->saber();
        const auto before = session.finalSnapshot();
        const auto result = execution.advance(0.0); // Replay owns its source clock.
        const auto* step = std::get_if<mdojo::SessionExecution::CompletedStep>(&result);
        if (!step || probe->ticks != static_cast<int>(i + 1) || execution.completedSteps() != i + 1 ||
            step->completedStepCount != i + 1 || step->session.snapshot.combat.frames != i + 1 ||
            step->session.snapshot.movement.frames != i + 1 ||
            std::fabs(step->capture.simulationTimeSeconds - double(i) * 0.02) > 1.0e-9 ||
            step->capture.replayLoopRestart != wrap || step->capture.acquisitionContinuityReset ||
            step->capture.live || step->capture.endAfterSample ||
            step->transition.reanchorKinematicHistory != wrap ||
            step->transition.resetPresentationHistory != wrap ||
            step->session.kinematicContinuityBroken != wrap ||
            step->trackingSourceTransitions != 0 || execution.sourceContinuity().mixed() ||
            std::memcmp(&step->capture.frame, &frames[index], sizeof(mdojo::TrackingFrame)) != 0 ||
            tracking.replayIdentity().sessionId != identity.sessionId ||
            tracking.replayIdentity().trackingFormatVersion != identity.trackingFormatVersion ||
            tracking.replayIdentity().persistedFrameSize != identity.persistedFrameSize) {
            return fail("replay wrap changed canonical evidence, origin or exactly-once metadata");
        }
        if (wrap) {
            const auto& currentBlade = probe->saber();
            const glm::vec3 crossing = (previousBlade.base + currentBlade.base) * 0.5f;
            if (navigation == glm::mat4(1.0f) || probe->worldFromTracking() != navigation ||
                step->session.view.worldFromTracking != navigation ||
                step->session.rulesDeltaSeconds <= 0.0f ||
                step->session.continuousSampleDeltaSeconds != 0.0f ||
                probe->continuityBreaks != static_cast<int>(i / frames.size()) ||
                probe->ticksAtLastBreak != static_cast<int>(i) ||
                probe->lastBreak != mdojo::KinematicContinuityBreak::SampleGap ||
                !probe->saberValid() || probe->saberSweepValid() || probe->impactMotionAvailable() ||
                mdojo::sweptSegmentPointDistance(previousBlade, currentBlade, crossing) > 1.0e-5f ||
                probe->sweptPointDistance(crossing) <= 0.1f ||
                step->session.snapshot.movement.rightHandTravelM != before.movement.rightHandTravelM ||
                step->session.snapshot.movement.rightHandTrackedSeconds !=
                    before.movement.rightHandTrackedSeconds) {
                return fail("replay wrap reset/integrated navigation or fabricated contact/movement");
            }
        } else if (i != 0 && index == 1) {
            if (step->session.continuousSampleDeltaSeconds <= 0.0f ||
                probe->worldFromTracking() != navigation || !probe->saberSweepValid() ||
                !probe->impactMotionAvailable() ||
                step->session.snapshot.movement.rightHandTravelM <= before.movement.rightHandTravelM ||
                step->session.snapshot.movement.rightHandTrackedSeconds <=
                    before.movement.rightHandTrackedSeconds) {
                return fail("ordinary replay interval did not resume contact/movement after wrap");
            }
        }
        if (probe->continuityBreaks != static_cast<int>(i / frames.size())) {
            return fail("replay wrap reset was missing, repeated or applied inside a pass");
        }
    }
    if (tracking.shutdown().status != mdojo::RecordingFinalizationStatus::NotAttempted ||
        replay_clock_fixture::bytes(path) != original) {
        return fail("turning replay rewrote originating evidence");
    }
    return true;
}

class FailureSource final : public mdojo::XRTrackingSource {
public:
    mdojo::OpenXRSampleResult sample(mdojo::XRSample&) override {
        ++samples;
        return {}; // Explicitly unavailable: use the existing canonical mock fallback.
    }
    std::uint64_t continuityGeneration() const noexcept override {
        ++generationQueries;
        return 0;
    }
    unsigned samples = 0;
    mutable unsigned generationQueries = 0;
};

bool checkFailedDomainStopsBeforeCapture(const std::filesystem::path& outDir) {
    using namespace session_failure_fixture;
    const auto directory = outDir / "failed-step";
    for (const unsigned completed : {0U, 1U}) {
        std::filesystem::remove_all(directory);
        FailureSource source;
        mdojo::TrackingPipelineConfig config;
        config.enableXR = true;
        config.borrowedXRSource = &source;
        mdojo::TrackingPipeline tracking(config);
        if (!tracking.beginRecording(directory.string()).started()) return fail("failed-step recorder not admitted");
        auto game = std::make_unique<Game>();
        auto* probe = game.get();
        mdojo::SessionRuntime session(std::move(game));
        mdojo::SessionExecution execution(tracking, session);
        if (completed != 0 && !std::holds_alternative<mdojo::SessionExecution::CompletedStep>(
                execution.advance(10.0))) return fail("failed-step control did not complete");
        const Evidence before(session);
        probe->arm(completed == 0 ? Fault::Hud : Fault::Update, completed == 0);
        bool original = false;
        try {
            (void)execution.advance(10.0 + completed * .02);
        } catch (...) {
            original = std::current_exception() == probe->failure;
        }
        const auto samples = source.samples, generations = source.generationQueries;
        bool terminal = false;
        try {
            (void)execution.advance(10.04);
        } catch (const std::logic_error&) { terminal = true; }
        const auto& receipt = tracking.shutdown();
        const auto read = mdojo::readBinarySessionFrames(std::string(receipt.completedPath));
        if (!original || !terminal || !before.preserved(session) ||
            probe->ticks != completed + 1 || source.samples != samples ||
            source.generationQueries != generations || samples != completed + 1 ||
            !receipt.completed() || receipt.framesWritten != completed + 1 ||
            !read.ok || read.frames.size() != completed + 1 ||
            read.frames.back().frameIndex != completed ||
            read.frames.back().appTimeSeconds != 10.0 + completed * .02) {
            return fail("failed domain resumed capture or conflated raw recording with completed steps");
        }
    }
    std::puts("failed domain capture: zero/completed state, retained raw frame and pre-capture guard PASS");
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const bool failureOnly = argc == 3 && std::strcmp(argv[2], "--failed-step-only") == 0;
    if (argc > 3 || (argc == 3 && !failureOnly)) return 1;
    const auto outDir = argc > 1 ? std::filesystem::path(argv[1])
        : std::filesystem::temp_directory_path() / "mdojo_session_execution_contract";
    if (!checkFailedDomainStopsBeforeCapture(outDir)) return 1;
    if (failureOnly) return 0;
    if (!checkAuthoritativeStepBoundary()) return 1;
    if (!checkHostAdmissionReceipt()) return 1;
    if (!checkReplayEndDoesNotCommitHostClock()) return 1;
    if (!checkReplayFaultDoesNotCommitHostClock(outDir)) return 1;
    if (!checkReplayWrapPreservesNavigationAndContact(outDir)) return 1;
    std::puts("session execution + host admission contract ok");
    return 0;
}
