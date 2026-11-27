// Finite canonical float evidence must remain representable through derived
// amplitude and its actual JSON writer. No renderer or native XR required.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>

#include "movement/ReachAmplitude.h"
#include "persistence/MovementSummaryWriter.h"
#include "tracking/TrackingFrameValidation.h"

namespace {
void require(bool good, const std::string& message) {
    if (!good) throw std::runtime_error(message);
}

struct NumericCase {
    const char* name;
    std::array<float, 3> head;
    std::array<float, 3> grip;
    float reference;
};

constexpr float kMax = std::numeric_limits<float>::max();
constexpr float kTiny = std::numeric_limits<float>::denorm_min();
const NumericCase kCases[] = {
    {"tiny-reference", {0, 0, 0}, {0.75f, 0, 0}, kTiny},
    {"ordinary", {0, 0, 0}, {0.3f, 0.4f, 0}, 0.25f},
    {"large-square", {0, 0, 0}, {1.0e20f, 0, 0}, 0.5f},
    {"opposite-extremes", {-kMax, -kMax, -kMax}, {kMax, kMax, kMax}, kTiny},
    {"subnormal-distance", {0, 0, 0}, {kTiny, 0, 0}, kTiny},
    {"large-reference", {0, 0, 0}, {0.75f, 0, 0}, kMax},
};

mdojo::TrackingFrame frameFor(const NumericCase& input) {
    mdojo::TrackingFrame frame;
    frame.headsetTracked = frame.rightControllerTracked = 1;
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::LiveXR);
    std::copy(input.head.begin(), input.head.end(), frame.headsetPose.position);
    std::copy(input.grip.begin(), input.grip.end(), frame.rightControllerPose.position);
    frame.bodyCalibration = mdojo::makeReachReferenceCalibration(
        input.reference, mdojo::BodyCalibrationSource::UserMeasured);
    return frame;
}

bool closeRelative(double actual, long double expected) {
    return std::isfinite(actual) &&
        std::fabs((static_cast<long double>(actual) - expected) / expected) < 1.0e-12L;
}

mdojo::MovementSummary checkNumericCase(const NumericCase& input) {
    auto frame = frameFor(input);
    require(mdojo::trackingFrameValidationIssue(frame, nullptr) ==
                mdojo::TrackingFrameValidationIssue::None,
            std::string(input.name) + ": test must use admitted canonical values");
    mdojo::ReachAmplitude amplitude;
    amplitude.update(0.0f, frame);
    amplitude.update(0.05f, frame);
    const auto measured = amplitude.summary();
    // Independent long-double hypot oracle avoids repeating the producer's
    // squared-norm implementation and catches both overflow and underflow.
    const long double dx = static_cast<long double>(input.grip[0]) - input.head[0];
    const long double dy = static_cast<long double>(input.grip[1]) - input.head[1];
    const long double dz = static_cast<long double>(input.grip[2]) - input.head[2];
    const long double radius = std::hypot(dx, dy, dz);
    require(closeRelative(measured.maxReferenceRatio, radius / input.reference),
            std::string(input.name) + ": accepted finite ratio overflowed or lost precision");
    require(closeRelative(measured.maxRadiusM, radius),
            std::string(input.name) + ": accepted finite radius overflowed or underflowed");
    require(measured.calibratedTrackedSeconds == 0.05f && !measured.evidenceSufficient &&
                measured.referenceMinM == input.reference &&
                measured.referenceMaxM == input.reference && measured.calibrationSourceMask == 1,
            std::string(input.name) + ": arithmetic changed evidence/provenance gates");

    // Exercise the public summary types and real formatter: fixing a private
    // intermediate alone must not narrow the result back to float at this seam.
    mdojo::MovementSummary summary;
    summary.reachMaxRadiusM = measured.maxRadiusM;
    summary.reachMaxReferenceRatio = measured.maxReferenceRatio;
    summary.reachCalibratedTrackedSeconds = measured.calibratedTrackedSeconds;
    summary.reachReferenceMinM = measured.referenceMinM;
    summary.reachReferenceMaxM = measured.referenceMaxM;
    summary.reachCalibrationSourceMask = measured.calibrationSourceMask;
    require(closeRelative(summary.reachMaxRadiusM, radius) &&
                closeRelative(summary.reachMaxReferenceRatio, radius / input.reference),
            std::string(input.name) + ": movement summary narrowed amplitude evidence");
    bool fit = false;
    const auto json = mdojo::movementSummaryJson(summary, &fit);
    require(fit && !json.empty(), std::string(input.name) + ": real summary JSON exceeded bounds");
    return summary;
}

void checkExistingObservationAndCalibrationGates() {
    auto frame = frameFor({"gates", {0, 0, 0}, {0.75f, 0, 0}, 0.5f});
    mdojo::ReachAmplitude amplitude;
    amplitude.update(0.05f, frame);
    require(amplitude.summary().maxRadiusM == 0.0 &&
                amplitude.summary().calibratedTrackedSeconds == 0.0f,
            "first observed endpoint invented an interval");
    amplitude.update(0.05f, frame);
    require(amplitude.summary().maxReferenceRatio == 1.5,
            "ratio above one was clamped");
    frame.bodyCalibration = mdojo::makeReachReferenceCalibration(
        0.25f, mdojo::BodyCalibrationSource::UserMeasured);
    frame.rightControllerPose.position[0] = 1.0f;
    amplitude.update(0.05f, frame);
    require(amplitude.summary().maxRadiusM == 1.0 &&
                amplitude.summary().maxReferenceRatio == 1.5 &&
                amplitude.summary().calibratedTrackedSeconds == 0.05f &&
                amplitude.summary().calibrationTransitions == 1,
            "calibration edit attributed its interval to a denominator");
    amplitude.update(0.05f, frame);
    require(amplitude.summary().maxReferenceRatio == 4.0,
            "same-calibration observation did not resume normalization");
    const float observed = amplitude.summary().calibratedTrackedSeconds;
    amplitude.breakKinematicContinuity();
    amplitude.update(0.05f, frame);
    frame.rightControllerTracked = 0;
    amplitude.update(0.05f, frame);
    frame.rightControllerTracked = 1;
    amplitude.update(0.05f, frame);
    amplitude.update(0.0f, frame);
    require(amplitude.summary().calibratedTrackedSeconds == observed,
            "continuity break, reacquisition or zero time invented normalized evidence");
    for (int i = 0; i < 110; ++i) amplitude.update(0.05f, frame);
    require(amplitude.summary().evidenceSufficient,
            "valid continuous observation no longer reaches the existing verdict gate");

    auto ordinary = frameFor(kCases[1]);
    mdojo::MovementCoverage coverage;
    coverage.update(0.0f, ordinary);
    coverage.update(0.05f, ordinary);
    require(closeRelative(coverage.summary().reachMaxRadiusM,
                          std::hypot(static_cast<long double>(0.3f), 0.4f)),
            "real movement coverage summary lost the measured radius");
    mdojo::ReachAmplitude turned;
    ordinary.headsetPose.orientation[1] = std::sin(0.65f);
    ordinary.headsetPose.orientation[3] = std::cos(0.65f);
    turned.update(0.0f, ordinary);
    turned.update(0.05f, ordinary);
    require(turned.summary().maxRadiusM == coverage.summary().reachMaxRadiusM,
            "head yaw changed rotation-invariant reach amplitude");
}

void emitCase(const NumericCase& input, const mdojo::MovementSummary& summary) {
    std::printf("{\"name\":\"%s\",\"head\":[%.17g,%.17g,%.17g],"
                "\"right\":[%.17g,%.17g,%.17g],\"reference\":%.17g,\"summary\":%s}",
                input.name, static_cast<double>(input.head[0]), static_cast<double>(input.head[1]),
                static_cast<double>(input.head[2]), static_cast<double>(input.grip[0]),
                static_cast<double>(input.grip[1]), static_cast<double>(input.grip[2]),
                static_cast<double>(input.reference), mdojo::movementSummaryJson(summary).c_str());
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const bool emit = argc == 2 && std::string(argv[1]) == "--json";
        std::array<mdojo::MovementSummary, std::size(kCases)> summaries;
        for (std::size_t i = 0; i < std::size(kCases); ++i) summaries[i] = checkNumericCase(kCases[i]);
        checkExistingObservationAndCalibrationGates();
        if (emit) {
            std::puts("[");
            for (std::size_t i = 0; i < std::size(kCases); ++i) {
                if (i != 0) std::puts(",");
                emitCase(kCases[i], summaries[i]);
            }
            std::puts("]");
        } else {
            std::puts("reach amplitude contract ok (6 numeric cases + gates/projection)");
        }
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
