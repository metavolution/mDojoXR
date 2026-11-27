#pragma once

// Translate process/operator options into tracking-source construction once at
// the composition root. Platform roots may differ in ownership: desktop can
// own an optional tracking-only OpenXR session, while Quest borrows the one
// graphics-backed XrSession from its presentation island. The canonical
// TrackingPipeline sees one explicit config either way.

#include "app/AppOptions.h"
#include "tracking/TrackingPipeline.h"

namespace mdojo {

[[nodiscard]] inline TrackingPipelineConfig resolveTrackingPipelineConfig(
    const AppOptions& options,
    XRTrackingSource* borrowedXRSource = nullptr) {
    const bool hostOwnsGraphicsXr = borrowedXRSource != nullptr;
    return TrackingPipelineConfig{
        .enableXR = hostOwnsGraphicsXr ? true : options.enableXR,
        .basicGame = hostOwnsGraphicsXr ? false : options.basicGame,
        .liveReachReferenceM = options.reachReferenceM,
        .guidedReachCalibration = options.guidedReachCalibration,
        .replayPath = options.replayPath,
        .replayOnce = options.replayOnce,
        .mockGuardDrill = options.mockGuardDrill,
        .mockQuestAutomation = options.questAutomatedTest,
        .mockQuestHeadYaw = questDiagnosticHeadYaw(options.questDiagnosticView),
        .mockQuestHeadYawStartSeconds = kQuestDiagnosticViewSettleSeconds,
        .mockQuestViewPose = questDiagnosticPose(options.questDiagnosticView),
        .mockControllerDropout = options.mockControllerDropout,
        .mockHeadsetDropout = options.mockHeadsetDropout,
        .borrowedXRSource = borrowedXRSource,
    };
}

}  // namespace mdojo
