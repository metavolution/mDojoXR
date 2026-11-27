#pragma once

// Compact POD tracking frame — the binary-serializable recorder truth.
// Deliberately separate from gameplay and renderer state (XR truth pipeline).
//
// This is the append-only canonical frame: head + two controllers + input
// state + explicit body-calibration evidence. v1 ended at byte 152; v2 appends
// BodyCalibration and is 160 bytes; v3 appends acquisition continuity and is
// 168 bytes (≈15.1 KB/s at 90 Hz). New fields belong at
// the tail only. Binary readers use the file header's frameSize to zero-extend
// older prefixes into the current struct, so historical raw evidence remains
// replayable without pretending it contained calibration that did not exist.

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "tracking/BodyCalibration.h"

namespace mdojo {

struct TrackingPose {
    float position[3]    = {0.0f, 0.0f, 0.0f};
    float orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f};  // x y z w
};

namespace ControllerButton {
    constexpr uint32_t Primary   = 1u << 0;  // A / X
    constexpr uint32_t Secondary = 1u << 1;  // B / Y
    constexpr uint32_t Menu      = 1u << 2;
    constexpr uint32_t Thumb     = 1u << 3;  // thumbstick click
}

// Persisted source provenance. Values 0/1 deliberately retain the original
// v1 source-boolean byte meanings, so existing recordings remain readable:
// false -> live XR, true -> the legacy non-XR fallback (classified as the
// original scripted saber mock because old files cannot distinguish it).
enum class TrackingSourceKind : uint8_t {
    LiveXR         = 0,
    MockSaber      = 1,
    Desktop        = 2,
    MockGuardDrill = 3,
};

inline bool isKnownTrackingSourceKind(uint8_t value) {
    return value <= static_cast<uint8_t>(TrackingSourceKind::MockGuardDrill);
}

inline bool trackingSourceIsSynthetic(TrackingSourceKind source) {
    return source != TrackingSourceKind::LiveXR;
}

struct ControllerState {
    float    trigger     = 0.0f;   // 0..1
    float    grip        = 0.0f;   // 0..1
    float    thumbstickX = 0.0f;   // -1..1
    float    thumbstickY = 0.0f;   // -1..1
    uint32_t buttons     = 0;      // ControllerButton bitmask
};

// Unknown is zero so historical prefixes retain absent evidence on expansion.
// NoReportedReset means ingress observed no announced origin change for this
// accepted sample; it is not proof of physical tracking continuity.
enum class AcquisitionContinuity : uint64_t {
    Unknown = 0,
    NoReportedReset = 1,
    Reset = 2,
};

struct TrackingFrame {
    uint64_t frameIndex             = 0;
    double   appTimeSeconds         = 0.0;
    // Source-local timestamp attached to the pose sample. For OpenXR this is
    // an XrTime at which poses were located (a graphics-backed provider should
    // use predictedDisplayTime); desktop/mock use deterministic app-time ns.
    // It is provenance, not a cross-source clock: appTimeSeconds remains the
    // canonical monotonic session timeline.
    int64_t  sourceTimestampNs = 0;

    TrackingPose headsetPose;
    TrackingPose leftControllerPose;
    TrackingPose rightControllerPose;

    uint8_t headsetTracked         = 0;
    uint8_t leftControllerTracked  = 0;
    uint8_t rightControllerTracked = 0;
    uint8_t sourceKind             = static_cast<uint8_t>(TrackingSourceKind::LiveXR);

    ControllerState leftController;
    ControllerState rightController;

    // Append-only v2 tail. Repeated per frame on purpose: a live-XR ->
    // desktop/mock fallback may change calibration provenance mid-run, and the
    // recording must preserve that boundary rather than storing one mutable
    // session-global guess.
    BodyCalibration bodyCalibration;

    // Append-only v3 tail. This edge belongs to this accepted frame, not to
    // a mutable session/global generation or a renderer recovery receipt.
    AcquisitionContinuity acquisitionContinuity = AcquisitionContinuity::Unknown;
};

inline constexpr std::size_t kTrackingFrameV1Size = 152;
inline constexpr std::size_t kTrackingFrameV2Size = 160;
static_assert(offsetof(TrackingFrame, sourceTimestampNs) == 16,
              "TrackingFrame source timestamp must retain its historical v1 byte offset");
static_assert(offsetof(TrackingFrame, bodyCalibration) == kTrackingFrameV1Size,
              "TrackingFrame v2 fields must remain append-only after the v1 prefix");
static_assert(offsetof(TrackingFrame, acquisitionContinuity) == kTrackingFrameV2Size,
              "TrackingFrame v3 must retain the complete v2 byte prefix");
static_assert(sizeof(TrackingFrame) == 168,
              "TrackingFrame layout changed — append only and bump tracking file version");
static_assert(std::is_trivially_copyable_v<TrackingFrame>,
              "TrackingFrame must remain raw-byte serializable");

}  // namespace mdojo
