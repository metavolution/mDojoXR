#pragma once

// One startup policy for recorder admission shared by every platform root.
// Recording is orthogonal to source selection: best-effort failure may degrade
// to an unrecorded run, while a required writer failure blocks the run before
// any authoritative session step is admitted.

#include <string>

#include "app/RecordingPolicy.h"
#include "tracking/TrackingPipeline.h"

namespace mdojo {

struct RecordingAdmission {
    RecordingPolicy policy = RecordingPolicy::Disabled;
    TrackingPipeline::RecordingStartStatus status =
        TrackingPipeline::RecordingStartStatus::WriterUnavailable;
    bool attempted = false;
    bool started = false;
    bool blocksRun = false;
};

[[nodiscard]] inline RecordingAdmission admitSessionRecording(
    TrackingPipeline& tracking,
    RecordingPolicy policy,
    const std::string& sessionDir) {
    RecordingAdmission admission;
    admission.policy = policy;
    if (!recordingEnabled(policy)) return admission;

    admission.attempted = true;
    const TrackingPipeline::RecordingStartResult result =
        tracking.beginRecording(sessionDir);
    admission.status = result.status;
    admission.started = result.started();
    admission.blocksRun = recordingRequired(policy) && !admission.started;
    return admission;
}

}  // namespace mdojo
