#include <cmath>
#include <cstdio>
#include <limits>

#include "app/SimulationClock.h"
#include "tracking/GuidedReachCalibration.h"

namespace {

static_assert(mdojo::GuidedReachCalibration::kMaxObservationGapSeconds ==
              mdojo::SimulationClock::kMaxContinuousSampleGapSeconds,
              "acquisition and session observation envelopes must agree");

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

mdojo::XRSample sampleAt(float radiusM) {
    mdojo::XRSample sample;
    sample.headTracked = true;
    sample.rightTracked = true;
    sample.head.position[0] = 0.0f;
    sample.head.position[1] = 1.6f;
    sample.head.position[2] = 0.0f;
    sample.rightPose.position[0] = radiusM;
    sample.rightPose.position[1] = 1.6f;
    sample.rightPose.position[2] = 0.0f;
    return sample;
}

bool checkDisabledAndAvailabilityAreExplicit() {
    mdojo::GuidedReachCalibration disabled(false);
    if (disabled.state().phase != mdojo::GuidedReachCalibrationPhase::Disabled) {
        return fail("disabled protocol did not expose Disabled state");
    }

    mdojo::GuidedReachCalibration calibration(true);
    if (calibration.state().phase != mdojo::GuidedReachCalibrationPhase::Unavailable) {
        return fail("enabled protocol claimed to be armed before a usable XR observation");
    }

    auto sample = sampleAt(0.72f);
    (void)calibration.observe(0.0, sample, true, false);
    if (calibration.state().phase != mdojo::GuidedReachCalibrationPhase::Armed) {
        return fail("observable explicit control did not arm calibration");
    }

    sample.rightTracked = false;
    (void)calibration.observe(0.1, sample, true, false);
    if (calibration.state().phase != mdojo::GuidedReachCalibrationPhase::Unavailable) {
        return fail("tracking loss was not visible as unavailable");
    }
    return true;
}

bool checkStableHoldCommitsAndExposesProgress() {
    mdojo::GuidedReachCalibration calibration(true);
    auto sample = sampleAt(0.72f);

    (void)calibration.observe(0.0, sample, true, true);
    auto state = calibration.state();
    if (state.phase != mdojo::GuidedReachCalibrationPhase::Sampling ||
        state.activeAttempt != 1 || state.sampleCount != 1 ||
        state.minimumHoldProgress != 0.0f) {
        return fail("first pressed sample did not start one explicit attempt");
    }

    sample = sampleAt(0.73f);
    for (int i = 1; i <= 10; ++i) {
        (void)calibration.observe(i * 0.05, sample, true, true);
    }
    state = calibration.state();
    if (state.minimumHoldProgress < 0.49f || state.minimumHoldProgress > 0.51f ||
        !state.stableSoFar || state.candidateReferenceM < 0.72f ||
        state.candidateReferenceM > 0.73f) {
        return fail("sampling read model did not expose bounded progress/stability");
    }

    sample = sampleAt(0.71f);
    for (int i = 11; i <= 22; ++i) {
        (void)calibration.observe(i * 0.05, sample, true, true);
    }
    const mdojo::BodyCalibration result = calibration.observe(1.15, sample, true, false);
    state = calibration.state();
    const auto summary = calibration.summary();
    if (!mdojo::reachReferenceAvailable(result) ||
        state.phase != mdojo::GuidedReachCalibrationPhase::Committed ||
        state.lastOutcome != mdojo::GuidedReachCalibrationOutcome::Committed ||
        state.outcomeRevision != 1 || summary.attempts != 1 || summary.commits != 1 ||
        summary.interruptions != 0 ||
        std::fabs(result.reachReferenceM - (0.72f + 10 * 0.73f + 12 * 0.71f) / 23) > 1.0e-6f ||
        std::fabs(state.lastCommittedReferenceM - summary.lastReferenceM) > 1.0e-6f) {
        return fail("stable explicit hold did not publish one committed read model/outcome");
    }

    // The terminal state is intentionally stable until a retry begins. This
    // gives the HUD an honest persistent acknowledgement without a timer.
    (void)calibration.observe(1.3, sample, true, false);
    if (calibration.state().phase != mdojo::GuidedReachCalibrationPhase::Committed) {
        return fail("committed acknowledgement vanished without a new attempt");
    }
    return true;
}

bool checkRejectedAttemptsHaveTypedReasonsAndRearm() {
    mdojo::GuidedReachCalibration calibration(true);
    auto sample = sampleAt(0.70f);

    (void)calibration.observe(0.0, sample, true, true);
    for (int i = 1; i <= 4; ++i) {
        (void)calibration.observe(i * 0.05, sample, true, true);
    }
    (void)calibration.observe(0.25, sample, true, false);
    auto state = calibration.state();
    if (state.phase != mdojo::GuidedReachCalibrationPhase::Rejected ||
        state.lastOutcome != mdojo::GuidedReachCalibrationOutcome::Rejected ||
        state.rejection != mdojo::GuidedReachCalibrationRejection::HoldTooShort ||
        state.outcomeRevision != 1) {
        return fail("short hold was not a typed rejection");
    }

    // A new press replaces the idle rejection with live sampling state.
    (void)calibration.observe(1.0, sample, true, true);
    sample = sampleAt(0.82f);  // > 8 cm total range; this attempt cannot stabilize.
    for (int i = 1; i <= 22; ++i) {
        (void)calibration.observe(1.0 + i * 0.05, sample, true, true);
    }
    state = calibration.state();
    if (state.phase != mdojo::GuidedReachCalibrationPhase::Sampling || state.stableSoFar) {
        return fail("unstable in-progress attempt was not visible before release");
    }
    (void)calibration.observe(2.15, sample, true, false);
    state = calibration.state();
    if (state.phase != mdojo::GuidedReachCalibrationPhase::Rejected ||
        state.rejection != mdojo::GuidedReachCalibrationRejection::Unstable ||
        state.outcomeRevision != 2) {
        return fail("unstable hold did not finish as one typed rejection");
    }
    return true;
}

bool checkDropoutRejectsActiveAttemptWithoutInventingCommit() {
    mdojo::GuidedReachCalibration calibration(true);
    auto sample = sampleAt(0.74f);
    (void)calibration.observe(0.0, sample, true, true);
    for (int i = 1; i <= 12; ++i) {
        (void)calibration.observe(i * 0.05, sample, true, true);
    }

    sample.rightTracked = false;
    (void)calibration.observe(0.7, sample, true, true);
    auto state = calibration.state();
    const auto summary = calibration.summary();
    if (state.phase != mdojo::GuidedReachCalibrationPhase::Unavailable ||
        state.lastOutcome != mdojo::GuidedReachCalibrationOutcome::Rejected ||
        state.rejection != mdojo::GuidedReachCalibrationRejection::TrackingUnavailable ||
        state.outcomeRevision != 1 || summary.commits != 0 || summary.interruptions != 1) {
        return fail("tracking dropout did not reject exactly one active attempt");
    }

    sample = sampleAt(0.74f);
    (void)calibration.observe(0.8, sample, true, false);
    state = calibration.state();
    if (state.phase != mdojo::GuidedReachCalibrationPhase::Rejected ||
        state.rejection != mdojo::GuidedReachCalibrationRejection::TrackingUnavailable) {
        return fail("recovered tracking did not expose the prior interruption for retry");
    }
    return true;
}

bool checkSparseReleaseCannotCommit() {
    mdojo::GuidedReachCalibration calibration(true);
    const auto sample = sampleAt(0.72f);
    (void)calibration.observe(0.0, sample, true, true);
    (void)calibration.observe(0.01, sample, true, true);
    const auto result = calibration.observe(1.2, sample, true, false);
    const auto summary = calibration.summary();
    if (mdojo::reachReferenceAvailable(result) || summary.attempts != 1 ||
        summary.commits != 0 || summary.interruptions != 1 ||
        calibration.state().outcomeRevision != 1 ||
        calibration.state().rejection != mdojo::GuidedReachCalibrationRejection::TrackingUnavailable) {
        return fail("unobserved release interval qualified a calibration hold");
    }
    for (double time : {1.25, 1.30}) {
        (void)calibration.observe(time, sample, true, false);
    }
    if (calibration.summary().interruptions != 1 || calibration.state().outcomeRevision != 1) {
        return fail("idle observations repeated a timing interruption");
    }
    return true;
}

bool checkObservationGapBoundary() {
    constexpr double limit = mdojo::SimulationClock::kMaxContinuousSampleGapSeconds;
    for (double gap : {std::nextafter(limit, 0.0), limit,
                       std::nextafter(limit, std::numeric_limits<double>::infinity())}) {
        for (bool pressed : {false, true}) {
            mdojo::GuidedReachCalibration calibration(true);
            const auto sample = sampleAt(0.72f);
            (void)calibration.observe(0.0, sample, true, true);
            const auto result = calibration.observe(gap, sample, true, pressed);
            const auto state = calibration.state();
            if (mdojo::reachReferenceAvailable(result)) return fail("short boundary hold committed");
            if (gap <= limit && pressed) {
                if (state.phase != mdojo::GuidedReachCalibrationPhase::Sampling ||
                    state.sampleCount != 2 || calibration.summary().interruptions != 0) {
                    return fail("admitted observation-gap boundary interrupted sampling");
                }
            } else if (state.outcomeRevision != 1 || calibration.summary().attempts != 1 ||
                       calibration.summary().interruptions != 1 || state.rejection !=
                       (gap > limit ? mdojo::GuidedReachCalibrationRejection::TrackingUnavailable
                                    : mdojo::GuidedReachCalibrationRejection::HoldTooShort)) {
                return fail("observation-gap boundary used the wrong terminal outcome");
            }
        }
    }
    return true;
}

bool checkInvalidTimeCannotCreditOrStartAHold() {
    const auto sample = sampleAt(0.72f);
    for (double badTime : {0.05, 0.04, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::infinity()}) {
        for (bool pressed : {false, true}) {
            mdojo::GuidedReachCalibration calibration(true);
            (void)calibration.observe(0.0, sample, true, true);
            (void)calibration.observe(0.05, sample, true, true);
            const auto result = calibration.observe(badTime, sample, true, pressed);
            if (mdojo::reachReferenceAvailable(result) || calibration.summary().attempts != 1 ||
                calibration.summary().commits != 0 || calibration.summary().interruptions != 1 ||
                calibration.state().phase != mdojo::GuidedReachCalibrationPhase::Unavailable ||
                calibration.state().outcomeRevision != 1 || calibration.state().rejection !=
                    mdojo::GuidedReachCalibrationRejection::TrackingUnavailable) {
                return fail("invalid held-sample time accumulated credit or restarted the hold");
            }
        }
        if (!std::isfinite(badTime)) {
            mdojo::GuidedReachCalibration idle(true);
            (void)idle.observe(badTime, sample, true, true);
            if (idle.summary().attempts != 0 || idle.state().outcomeRevision != 0 ||
                !std::isfinite(idle.state().holdSeconds)) {
                return fail("non-finite idle time started or poisoned a calibration attempt");
            }
        }
    }
    return true;
}

bool checkTimingInterruptionPreservesReferenceAndAllowsRetry() {
    mdojo::GuidedReachCalibration calibration(true);
    auto sample = sampleAt(0.74f);
    for (int i = 0; i <= 22; ++i) {
        (void)calibration.observe(i * 0.05, sample, true, true);
    }
    if (!mdojo::reachReferenceAvailable(calibration.observe(1.15, sample, true, false))) {
        return fail("reference preservation fixture could not commit initial calibration");
    }
    sample = sampleAt(0.80f);
    (void)calibration.observe(1.20, sample, true, true);
    (void)calibration.observe(1.25, sample, true, true);
    (void)calibration.observe(2.0, sample, true, true);
    if (calibration.summary().attempts != 2 || calibration.summary().commits != 1 ||
        calibration.summary().interruptions != 1 || calibration.state().outcomeRevision != 2 ||
        std::fabs(calibration.state().lastCommittedReferenceM - 0.74f) > 1.0e-6f) {
        return fail("held-sample gap restarted an attempt or lost the committed reference");
    }
    (void)calibration.observe(2.05, sample, true, false);
    for (int i = 0; i <= 22; ++i) {
        (void)calibration.observe(2.10 + i * 0.05, sample, true, true);
    }
    const auto result = calibration.observe(3.25, sample, true, false);
    if (!mdojo::reachReferenceAvailable(result) ||
        std::fabs(result.reachReferenceM - 0.80f) > 1.0e-6f ||
        calibration.summary().attempts != 3 || calibration.summary().commits != 2 ||
        calibration.summary().interruptions != 1 || calibration.state().outcomeRevision != 3) {
        return fail("fresh dense retry did not commit once after timing interruption");
    }
    return true;
}

bool checkDenseHoldDurationLimitsAreUnchanged() {
    // Binary-exact sample times isolate hold-window boundaries from rounding
    // in the separate 0.1-second observation-gap boundary contract.
    for (int releaseTick : {64, 512, 520}) {
        mdojo::GuidedReachCalibration calibration(true);
        const auto sample = sampleAt(0.72f);
        for (int i = 0; i < releaseTick; ++i) {
            (void)calibration.observe(i / 64.0, sample, true, true);
        }
        const auto result = calibration.observe(releaseTick / 64.0, sample, true, false);
        if (releaseTick <= 512) {
            if (!mdojo::reachReferenceAvailable(result) || calibration.summary().commits != 1) {
                return fail("continuous hold at an admitted duration boundary did not commit");
            }
        } else if (mdojo::reachReferenceAvailable(result) ||
                   calibration.state().rejection != mdojo::GuidedReachCalibrationRejection::HoldTooLong ||
                   calibration.summary().interruptions != 1) {
            return fail("continuous overlong hold lost its duration rejection");
        }
    }
    return true;
}

}  // namespace

int main() {
    if (!checkSparseReleaseCannotCommit() ||
        !checkObservationGapBoundary() ||
        !checkInvalidTimeCannotCreditOrStartAHold() ||
        !checkTimingInterruptionPreservesReferenceAndAllowsRetry() ||
        !checkDenseHoldDurationLimitsAreUnchanged() ||
        !checkDisabledAndAvailabilityAreExplicit() ||
        !checkStableHoldCommitsAndExposesProgress() ||
        !checkRejectedAttemptsHaveTypedReasonsAndRearm() ||
        !checkDropoutRejectsActiveAttemptWithoutInventingCommit()) {
        return 1;
    }
    std::printf("guided reach calibration contract ok\n");
    return 0;
}
