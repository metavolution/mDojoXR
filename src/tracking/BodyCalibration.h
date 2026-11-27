#pragma once

// Explicit body-scale evidence carried with canonical tracking truth.
//
// The important scientific rule is negative as much as positive: mDojoXR does
// NOT estimate a human's arm length or reach capacity from extreme controller
// samples. A reach normalization is allowed only when the active source owns an
// explicit reference measurement (user supplied for live XR, authored for a
// deterministic synthetic body model). Missing calibration remains a normal,
// first-class state; absolute-metre analytics continue to work while normalized
// amplitude stays unassessed.
//
// `reachReferenceM` is deliberately a *measurement protocol value*, not an
// anthropometric claim. Protocol v1 means: distance from the tracked headset
// origin to the lead-controller grip in a source-declared comfortable full-
// reach reference pose. Runtime reach amplitude is expressed as observed
// head-to-grip radius / this denominator. Values above 1 are possible and are
// preserved rather than silently clamped; they can mean the player exceeded
// the calibration pose, changed posture, or that the calibration deserves
// review.
//
// This POD is embedded in every TrackingFrame rather than kept as mutable
// session configuration. Source fallback can therefore change calibration
// provenance without rewriting earlier evidence, and replay remains completely
// self-contained.

#include <cmath>
#include <cstdint>

namespace mdojo {

enum class BodyCalibrationSource : uint8_t {
    None = 0,
    UserMeasured = 1,
    SyntheticAuthored = 2,
};

inline constexpr uint16_t kBodyCalibrationProtocolRevision = 1;

namespace BodyCalibrationFlag {
inline constexpr uint8_t ReachReferenceValid = 1u << 0;
inline constexpr uint8_t KnownMask = ReachReferenceValid;
}  // namespace BodyCalibrationFlag

struct BodyCalibration {
    float    reachReferenceM = 0.0f;
    uint8_t  source = static_cast<uint8_t>(BodyCalibrationSource::None);
    uint8_t  flags = 0;
    uint16_t protocolRevision = 0;
};
static_assert(sizeof(BodyCalibration) == 8, "BodyCalibration must stay an append-only 8-byte POD");

[[nodiscard]] inline bool isKnownBodyCalibrationSource(uint8_t value) noexcept {
    return value <= static_cast<uint8_t>(BodyCalibrationSource::SyntheticAuthored);
}

[[nodiscard]] inline const char* bodyCalibrationSourceName(BodyCalibrationSource source) noexcept {
    switch (source) {
        case BodyCalibrationSource::None: return "none";
        case BodyCalibrationSource::UserMeasured: return "user-measured";
        case BodyCalibrationSource::SyntheticAuthored: return "synthetic-authored";
    }
    return "unknown";
}

// Structural validity of canonical calibration evidence. Deliberately avoids
// anthropometric plausibility thresholds: those would be policy, not binary
// integrity. The only numerical requirements are finite and strictly positive.
[[nodiscard]] inline bool bodyCalibrationValid(const BodyCalibration& calibration) noexcept {
    if (!std::isfinite(calibration.reachReferenceM)) return false;
    if (!isKnownBodyCalibrationSource(calibration.source)) return false;
    if ((calibration.flags & ~BodyCalibrationFlag::KnownMask) != 0) return false;

    const bool hasReach =
        (calibration.flags & BodyCalibrationFlag::ReachReferenceValid) != 0;
    if (!hasReach) {
        return calibration.reachReferenceM == 0.0f &&
               calibration.source == static_cast<uint8_t>(BodyCalibrationSource::None) &&
               calibration.protocolRevision == 0;
    }

    return calibration.reachReferenceM > 0.0f &&
           calibration.source != static_cast<uint8_t>(BodyCalibrationSource::None) &&
           calibration.protocolRevision == kBodyCalibrationProtocolRevision;
}

[[nodiscard]] inline bool reachReferenceAvailable(const BodyCalibration& calibration) noexcept {
    return bodyCalibrationValid(calibration) &&
           (calibration.flags & BodyCalibrationFlag::ReachReferenceValid) != 0;
}

[[nodiscard]] inline BodyCalibration makeReachReferenceCalibration(
    float reachReferenceM, BodyCalibrationSource source) noexcept {
    if (!std::isfinite(reachReferenceM) || reachReferenceM <= 0.0f ||
        source == BodyCalibrationSource::None) {
        return {};
    }
    return BodyCalibration{
        .reachReferenceM = reachReferenceM,
        .source = static_cast<uint8_t>(source),
        .flags = BodyCalibrationFlag::ReachReferenceValid,
        .protocolRevision = kBodyCalibrationProtocolRevision,
    };
}

}  // namespace mdojo
