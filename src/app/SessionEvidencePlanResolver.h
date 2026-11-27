#pragma once

// Composition-edge projection from raw process options to durable evidence
// storage/publication values. This is the only SessionEvidencePlan layer that knows AppOptions.

#include "app/AppOptions.h"
#include "app/SessionEvidencePlan.h"

namespace mdojo {

[[nodiscard]] inline SessionEvidencePlan resolveSessionEvidencePlan(
    const AppOptions& options) {
    SessionEvidencePlan plan;
    plan.sessionDir = options.sessionDir;
    plan.screenshot.path = options.screenshotPath;
    // Normalize the request once at the composition edge. Downstream evidence
    // code can treat zero as "not requested" without reinterpreting raw CLI
    // sentinel values or risking a signed-to-unsigned conversion later.
    plan.screenshot.targetFrame =
        options.screenshotFrame > 0 ? options.screenshotFrame : 0;
    plan.screenshot.timed = options.testDurationSeconds > 0;
    plan.saveReinterpretation = options.saveReinterpretation;
    return plan;
}

}  // namespace mdojo
