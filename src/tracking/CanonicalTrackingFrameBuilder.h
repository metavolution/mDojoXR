#pragma once

// The single authority that maps a selected XRSample into recorder-compatible
// tracking truth. It owns only the monotonically increasing canonical frame
// index; source selection stays in TrackingPipeline and persistence stays in
// TrackingRecorder. Keeping this mapping explicit prevents recorder health or
// binary IO from becoming an accidental input-source authority.

#include <cstdint>

#include "tracking/TrackingFrame.h"
#include "xr/XRTrackingSource.h"

namespace mdojo {

class CanonicalTrackingFrameBuilder {
public:
    // Build a candidate without changing the sequence. TrackingPipeline
    // validates this value before admitting it, so a malformed source sample
    // cannot create a gap in recorder-truth frame indices.
    TrackingFrame previewFrame(const XRSample& sample, double appTimeSeconds,
                               TrackingSourceKind sourceKind,
                               BodyCalibration bodyCalibration = {},
                               bool acquisitionContinuityReset = false) const {
        TrackingFrame frame;
        frame.frameIndex             = m_nextFrameIndex;
        frame.appTimeSeconds         = appTimeSeconds;
        frame.sourceTimestampNs = sample.sourceTimestampNs;
        frame.headsetPose            = sample.head;
        frame.leftControllerPose     = sample.leftPose;
        frame.rightControllerPose    = sample.rightPose;
        frame.headsetTracked         = sample.headTracked ? 1 : 0;
        frame.leftControllerTracked  = sample.leftTracked ? 1 : 0;
        frame.rightControllerTracked = sample.rightTracked ? 1 : 0;
        frame.sourceKind             = static_cast<uint8_t>(sourceKind);
        frame.leftController         = sample.leftState;
        frame.rightController        = sample.rightState;
        frame.bodyCalibration        = bodyCalibration;
        frame.acquisitionContinuity = acquisitionContinuityReset
            ? AcquisitionContinuity::Reset : AcquisitionContinuity::NoReportedReset;
        return frame;
    }

    // Call only after the corresponding preview frame has passed the tracking
    // boundary's semantic admission checks.
    void acceptFrame() { ++m_nextFrameIndex; }

    uint64_t nextFrameIndex() const { return m_nextFrameIndex; }

private:
    uint64_t m_nextFrameIndex = 0;
};

}  // namespace mdojo
