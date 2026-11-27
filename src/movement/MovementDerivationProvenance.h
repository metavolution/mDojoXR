#pragma once

// MovementDerivationProvenance — one tiny authority for the semantic revision
// of derived movement evidence.
//
// Raw `.mdojoxr` TrackingFrames remain the durable scientific truth. Movement
// summaries, grades, career bests, and adaptive focus are interpretations of
// that truth and therefore need a versioned semantic identity of their own.
// Increment kMovementDerivationRevision whenever a change can make two values
// with the same field name no longer directly comparable (coordinate/body
// frame, continuity/time policy, evidence gates, reach grid, symmetry model,
// flow model, etc.). Pure presentation/coaching wording changes do not require
// a revision.
//
// Persistence records these values; it never drives them. The numeric revision
// is used by runtime career compatibility policy, while the descriptive strings
// make per-session sidecars self-explanatory to review tooling and humans.

#include <cstdint>

namespace mdojo {

inline constexpr uint32_t kMovementDerivationRevision = 4;
inline constexpr const char* kMovementDerivationRevisionName =
    "mdojoxr.movementDerivation.v4";
inline constexpr const char* kMovementObservationClockName =
    "continuous-observed-endpoints-v2";
inline constexpr const char* kMovementBodyFrameName =
    "head-relative-yaw-v1";
inline constexpr const char* kReachDerivationModelName =
    "polar-continuous-dwell-front-envelope-v2";
inline constexpr const char* kReachAmplitudeModelName =
    "explicit-head-to-grip-reference-ratio-v1";
inline constexpr const char* kBodyCalibrationProtocolName =
    "headset-to-lead-grip-comfortable-full-reach-v1";
inline constexpr const char* kSymmetryDerivationModelName =
    "bilateral-continuous-observation-normalized-path-rate-v3";
inline constexpr const char* kBilateralSpatialSymmetryModelName =
    "mirrored-polar-dwell-overlap-v1";
inline constexpr const char* kFlowDerivationModelName =
    "ema-velocity-acceleration-ratio-v1";

}  // namespace mdojo
