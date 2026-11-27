#pragma once

// Immutable publication values for one session.
//
// SessionRunPlan answers "what does this run mean?". SessionEvidencePlan
// answers "where should durable evidence be stored/published?". Tracking
// acquisition provenance comes from TrackingPipeline itself. Keeping these
// questions separate avoids turning filesystem paths into gameplay semantics
// or duplicating tracking-owner facts in an application plan.

#include <string>

namespace mdojo {

struct ScreenshotEvidenceRequest {
    std::string path;
    int targetFrame = 0;
    bool timed = false;

    [[nodiscard]] bool requested() const noexcept { return targetFrame > 0 || timed; }
};

struct SessionEvidencePlan {
    std::string sessionDir;
    ScreenshotEvidenceRequest screenshot{};
    bool saveReinterpretation = false;
};

}  // namespace mdojo
