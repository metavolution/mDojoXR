#pragma once

// Canonical semantic gate for persisted tracking truth. Container CRCs prove
// bytes were not damaged; this gate proves those bytes are safe to become a
// simulation clock and pose/input data. Both writer and reader use it so a
// completed live recording is replay-valid by construction.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

#include "tracking/TrackingFrame.h"

namespace mdojo {

// The accepted-frame path only needs a compact verdict. Text belongs to the
// cold persistence/replay diagnostic path, where an operator can act on it.
// Keeping those responsibilities separate avoids constructing strings for
// every valid live frame while retaining precise corrupt-recording errors.
enum class TrackingFrameValidationIssue : uint8_t {
    None,
    NonFiniteValue,
    UnknownSourceKind,
    InvalidBodyCalibration,
    NonMonotonicFrameIndex,
    NonMonotonicAppTime,
    UnknownAcquisitionContinuity,
};

inline bool finiteTrackingPose(const TrackingPose& pose) noexcept {
    for (float value : pose.position) {
        if (!std::isfinite(value)) return false;
    }
    for (float value : pose.orientation) {
        if (!std::isfinite(value)) return false;
    }
    return true;
}

inline bool finiteControllerState(const ControllerState& controller) noexcept {
    return std::isfinite(controller.trigger) &&
           std::isfinite(controller.grip) &&
           std::isfinite(controller.thumbstickX) &&
           std::isfinite(controller.thumbstickY);
}

[[nodiscard]] inline TrackingFrameValidationIssue trackingFrameValidationIssue(
    const TrackingFrame& frame, const TrackingFrame* previous) noexcept {
    if (!std::isfinite(frame.appTimeSeconds) ||
        !finiteTrackingPose(frame.headsetPose) ||
        !finiteTrackingPose(frame.leftControllerPose) ||
        !finiteTrackingPose(frame.rightControllerPose) ||
        !finiteControllerState(frame.leftController) ||
        !finiteControllerState(frame.rightController) ||
        !std::isfinite(frame.bodyCalibration.reachReferenceM)) {
        return TrackingFrameValidationIssue::NonFiniteValue;
    }
    if (!isKnownTrackingSourceKind(frame.sourceKind)) {
        return TrackingFrameValidationIssue::UnknownSourceKind;
    }
    if (!bodyCalibrationValid(frame.bodyCalibration)) {
        return TrackingFrameValidationIssue::InvalidBodyCalibration;
    }
    if (static_cast<uint64_t>(frame.acquisitionContinuity) >
        static_cast<uint64_t>(AcquisitionContinuity::Reset)) {
        return TrackingFrameValidationIssue::UnknownAcquisitionContinuity;
    }
    if (previous && frame.frameIndex <= previous->frameIndex) {
        return TrackingFrameValidationIssue::NonMonotonicFrameIndex;
    }
    if (previous && frame.appTimeSeconds < previous->appTimeSeconds) {
        return TrackingFrameValidationIssue::NonMonotonicAppTime;
    }
    return TrackingFrameValidationIssue::None;
}

inline const char* trackingFrameValidationIssueName(
    TrackingFrameValidationIssue issue) noexcept {
    switch (issue) {
        case TrackingFrameValidationIssue::None: return "valid tracking frame";
        case TrackingFrameValidationIssue::NonFiniteValue: return "non-finite tracking value";
        case TrackingFrameValidationIssue::UnknownSourceKind: return "unknown tracking source kind";
        case TrackingFrameValidationIssue::InvalidBodyCalibration:
            return "invalid body calibration evidence";
        case TrackingFrameValidationIssue::NonMonotonicFrameIndex:
            return "non-monotonic frame index";
        case TrackingFrameValidationIssue::NonMonotonicAppTime:
            return "non-monotonic app time";
        case TrackingFrameValidationIssue::UnknownAcquisitionContinuity:
            return "unknown acquisition continuity evidence";
    }
    return "unknown tracking validation issue";
}

// Persistence/replay retain detailed, operator-facing diagnostics. The writer
// can reuse its already-computed verdict through this formatter, avoiding a
// second semantic scan and keeping string work strictly on rejection.
inline void formatTrackingFrameValidationError(TrackingFrameValidationIssue issue,
                                               std::size_t ordinal,
                                               std::string& error,
                                               const char* frameContext = "replay") {
    error = trackingFrameValidationIssueName(issue);
    error += " at ";
    error += frameContext != nullptr ? frameContext : "tracking";
    error += " frame ";
    error += std::to_string(ordinal);
}

// Compatibility wrapper for callers that need both semantic admission and a
// diagnostic. Accepted frames return before constructing any error text.
inline bool validateTrackingFrame(const TrackingFrame& frame,
                                  const TrackingFrame* previous,
                                  std::size_t ordinal,
                                  std::string& error,
                                  const char* frameContext = "replay") {
    const TrackingFrameValidationIssue issue = trackingFrameValidationIssue(frame, previous);
    if (issue == TrackingFrameValidationIssue::None) return true;

    formatTrackingFrameValidationError(issue, ordinal, error, frameContext);
    return false;
}

}  // namespace mdojo
