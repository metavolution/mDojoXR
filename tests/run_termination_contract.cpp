#include <cmath>
#include <cstdio>
#include <limits>

#include "app/RunTermination.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool expect(const mdojo::RunTerminationPolicy& policy,
            const mdojo::RunTerminationFacts& facts,
            mdojo::SessionTerminationReason expected) {
    const auto actual = mdojo::resolveRunTermination(policy, facts);
    if (!actual.has_value() || *actual != expected) {
        return fail("unexpected termination reason");
    }
    return true;
}

bool checkNoStopAndDisabledLimits() {
    if (mdojo::resolveRunTermination({}, {}).has_value()) {
        return fail("unbounded active run stopped");
    }
    return !mdojo::resolveRunTermination({
        .maxFrames = -1,
        .sessionSeconds = -1,
    }, {
        .completedFrames = 100,
        .simulationTimeSeconds = 999.0,
    }).has_value() || fail("negative limits must remain disabled");
}

bool checkPriorityAndIndividualStops() {
    using mdojo::SessionTerminationReason;
    if (!expect({.maxFrames = 10}, {.completedFrames = 10},
                SessionTerminationReason::FrameLimit)) return false;
    if (!expect({.sessionSeconds = 30}, {.simulationTimeSeconds = 30.0},
                SessionTerminationReason::SourceTimeLimit)) return false;
    if (!expect({}, {.gameplayComplete = true}, SessionTerminationReason::GameplayComplete)) {
        return false;
    }
    if (!expect({}, {.replayCompleteAfterSample = true},
                SessionTerminationReason::ReplayComplete)) {
        return false;
    }
    if (!expect({.recordingRequired = true}, {.recordingFailed = true},
                SessionTerminationReason::RecordingFailed)) {
        return false;
    }
    return expect({
        .maxFrames = 10,
        .sessionSeconds = 30,
    }, {
        .completedFrames = 10,
        .simulationTimeSeconds = 30.0,
        .gameplayComplete = true,
    }, SessionTerminationReason::FrameLimit);
}

bool checkReplayCompletionPriority() {
    using mdojo::SessionTerminationReason;
    // An operator's requested bound remains first, but a terminal replay
    // sample is more truthful than a gameplay completion caused by re-running
    // current rules against that final recorded pose.
    if (!expect({
            .sessionSeconds = 30,
        }, {
            .simulationTimeSeconds = 30.0,
            .replayCompleteAfterSample = true,
            .gameplayComplete = true,
        }, SessionTerminationReason::SourceTimeLimit)) return false;
    return expect({}, {
        .replayCompleteAfterSample = true,
        .gameplayComplete = true,
    }, SessionTerminationReason::ReplayComplete);
}

bool checkRequiredRecordingFailureWins() {
    using mdojo::SessionTerminationReason;
    if (!expect({
        .maxFrames = 10,
        .sessionSeconds = 30,
        .recordingRequired = true,
    }, {
        .completedFrames = 10,
        .simulationTimeSeconds = 30.0,
        .recordingFailed = true,
        .gameplayComplete = true,
    }, SessionTerminationReason::RecordingFailed)) return false;

    // Best-effort recording failure is still surfaced by finalization, but it
    // must not stop the active run. This is exactly why policy and facts are
    // separate values rather than one ambiguous "failure" boolean.
    return !mdojo::resolveRunTermination(
        {.recordingRequired = false}, {.recordingFailed = true}).has_value() ||
        fail("best-effort recording failure stopped the active run");
}

bool checkMalformedTimeDoesNotForceStop() {
    return !mdojo::resolveRunTermination({
        .sessionSeconds = 30,
    }, {
        .simulationTimeSeconds = std::numeric_limits<double>::quiet_NaN(),
    }).has_value() || fail("non-finite simulation time forced a session stop");
}

bool checkFinalTerminationReconcilesFlushFailure() {
    using mdojo::SessionTerminationReason;
    if (mdojo::finalizeRunTermination(SessionTerminationReason::FrameLimit, true) !=
        SessionTerminationReason::RecordingFailed) {
        return fail("required recorder flush failure did not become recording-failed");
    }
    if (mdojo::finalizeRunTermination(SessionTerminationReason::SourceTimeLimit, false) !=
        SessionTerminationReason::SourceTimeLimit) {
        return fail("successful recorder flush changed the loop termination reason");
    }
    if (mdojo::finalizeRunTermination(SessionTerminationReason::HostFailure, true) !=
        SessionTerminationReason::HostFailure) {
        return fail("recorder flush failure hid host-failure provenance");
    }
    return true;
}

bool checkCanonicalFinalizationPolicy() {
    using mdojo::SessionTerminationReason;
    const mdojo::RunFinalization required = mdojo::finalizeRun(
        SessionTerminationReason::FrameLimit, false, true, true);
    if (required.terminationReason != SessionTerminationReason::RecordingFailed ||
        !required.requiredRecordingFailure || !required.incompleteRun() ||
        !required.shouldExitFailure()) {
        return fail("required recorder failure did not produce an incomplete finalization");
    }

    const mdojo::RunFinalization bestEffort = mdojo::finalizeRun(
        SessionTerminationReason::FrameLimit, false, true, false);
    if (bestEffort.terminationReason != SessionTerminationReason::FrameLimit ||
        bestEffort.requiredRecordingFailure || bestEffort.incompleteRun() ||
        !bestEffort.shouldExitFailure()) {
        return fail("best-effort recorder failure changed progression or exit policy");
    }

    const mdojo::RunFinalization host = mdojo::finalizeRun(
        SessionTerminationReason::FrameLimit, true, true, true);
    if (host.terminationReason != SessionTerminationReason::HostFailure ||
        !host.incompleteRun() || !host.shouldExitFailure()) {
        return fail("host failure did not remain the primary finalization reason");
    }

    const mdojo::RunFinalization teardown = mdojo::finalizeRun(
        SessionTerminationReason::GameplayComplete, false, false, false, true);
    if (teardown.terminationReason != SessionTerminationReason::GameplayComplete ||
        teardown.incompleteRun() || !teardown.shouldExitFailure() ||
        !teardown.presentationRetirementFailure) {
        return fail("presentation retirement failure rewrote durable session semantics");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkNoStopAndDisabledLimits()) return 1;
    if (!checkPriorityAndIndividualStops()) return 1;
    if (!checkReplayCompletionPriority()) return 1;
    if (!checkRequiredRecordingFailureWins()) return 1;
    if (!checkMalformedTimeDoesNotForceStop()) return 1;
    if (!checkFinalTerminationReconcilesFlushFailure()) return 1;
    if (!checkCanonicalFinalizationPolicy()) return 1;
    std::printf("run termination contract ok\n");
    return 0;
}
