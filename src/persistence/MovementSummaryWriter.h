#pragma once

// Movement summary sidecar — the movement-pillar counterpart to
// CombatSummaryWriter.h. Serialises a MovementSummary (movement/
// MovementCoverage.h) to a small JSON document (schema
// mdojoxr.movementSummary.v3) written next to the .mdojoxr recording, or to
// the session dir when not recording, so a run's live coaching history
// survives into report/review without re-simulating.
//
// Combat truth already had this (CombatSummaryWriter); movement coaching did
// not, even though the vision's Core Goals describe the same
// capture->persist->review loop for both pillars. Same hand-rolled-JSON
// approach on purpose: no JSON dependency, fixed tiny shape, header-only and
// Vulkan-free so tests validate the document headless.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "movement/BilateralSpatialSymmetry.h"
#include "movement/FlowQuality.h"
#include "movement/HandStep.h"
#include "movement/MovementDerivationProvenance.h"
#include "movement/MovementCoverage.h"
#include "movement/OffHandGuardCoverage.h"
#include "movement/ReachAmplitude.h"
#include "movement/ReachCoverage.h"
#include "persistence/BoundedFormat.h"
#include "persistence/SessionArtifactSchemas.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

// `ok` (optional) is true only for finite summary values and a complete document.
// Non-finite input returns an empty string; finite input retains the bounded
// formatter's buffer content even on truncation. Persistence callers must use
// `ok` to admit publication.
inline std::string movementSummaryJson(const MovementSummary& s, bool* ok = nullptr,
                                       uint64_t recordingSessionId = 0) {
    // JSON has no NaN/infinity number literals. Check the serialized metrics
    // here so both originating sidecars and replay bundles share admission;
    // replacing an invalid observation with zero would invent movement evidence.
    const double values[] = {
        s.durationSeconds,
        s.promptActiveSeconds,
        s.rightHandTravelM, s.leftHandTravelM,
        s.rightHandTrackedSeconds, s.leftHandTrackedSeconds,
        s.bilateralHandTrackedSeconds,
        s.travelAsymmetryIndex,
        s.bilateralSpatialTrackedSeconds, s.bilateralSpatialSymmetry01,
        s.reachEnvelopeCoverage01, s.reachTrackedSeconds,
        s.reachMaxRadiusM, s.reachMaxReferenceRatio,
        s.reachCalibratedTrackedSeconds,
        s.reachReferenceMinM, s.reachReferenceMaxM,
        s.crossBodyTrackedSeconds, s.crossBodyReachSeconds, s.crossBodyCoverage01,
        s.flowSmoothness01, s.flowSampleSeconds,
        s.stillnessSeconds, s.peakHandSpeedMps,
        s.offHandGuardTrackedSeconds, s.offHandGuardRaisedSeconds,
        s.offHandGuardCoverage01,
    };
    for (double value : values) {
        if (!std::isfinite(value)) {
            if (ok) *ok = false;
            return {};
        }
    }
    char buf[4096];  // bounded document with headroom for calibration provenance
    // Amplitude values/reference bounds use round-trip double precision below:
    // fixed decimals would erase small positive evidence or its denominator.
    const bool fit = formatInto(buf, sizeof(buf),
        "{\n"
        "  \"schema\": \"%s\",\n"
        "  \"recordingSessionId\": %llu,\n"
        "  \"derivation\": {\n"
        "    \"revision\": %u,\n"
        "    \"revisionName\": \"%s\",\n"
        "    \"observationClock\": \"%s\",\n"
        "    \"bodyFrame\": \"%s\",\n"
        "    \"reachModel\": \"%s\",\n"
        "    \"reachAmplitudeModel\": \"%s\",\n"
        "    \"bodyCalibrationProtocol\": \"%s\",\n"
        "    \"symmetryModel\": \"%s\",\n"
        "    \"bilateralSpatialSymmetryModel\": \"%s\",\n"
        "    \"flowModel\": \"%s\",\n"
        "    \"reachSectors\": %d,\n"
        "    \"reachBands\": %d,\n"
        "    \"reachVerdictSeconds\": %.3f,\n"
        "    \"reachVisitedSeconds\": %.3f,\n"
        "    \"reachMinDistanceM\": %.3f,\n"
        "    \"reachAmplitudeVerdictSeconds\": %.3f,\n"
        "    \"handTeleportCutoffM\": %.3f,\n"
        "    \"symmetryMinTravelM\": %.3f,\n"
        "    \"symmetryMinTrackedSecondsPerHand\": %.3f,\n"
        "    \"symmetryMinBilateralTrackedSeconds\": %.3f,\n"
        "    \"bilateralSpatialVerdictSeconds\": %.3f,\n"
        "    \"flowVerdictSeconds\": %.3f,\n"
        "    \"flowEmaTauSeconds\": %.3f,\n"
        "    \"crossBodyEvidenceSeconds\": %.3f,\n"
        "    \"offHandGuardEvidenceSeconds\": %.3f\n"
        "  },\n"
        "  \"frames\": %u,\n"
        "  \"durationSeconds\": %.3f,\n"
        "  \"overheadPrompts\": %u,\n"
        "  \"lowGuardPrompts\": %u,\n"
        "  \"sidewaysPrompts\": %u,\n"
        "  \"crossBodyPrompts\": %u,\n"
        "  \"offHandPrompts\": %u,\n"
        "  \"handSymmetryPrompts\": %u,\n"
        "  \"promptActiveSeconds\": %.3f,\n"
        "  \"rightHandTravelM\": %.3f,\n"
        "  \"leftHandTravelM\": %.3f,\n"
        "  \"rightHandTrackedSeconds\": %.3f,\n"
        "  \"leftHandTrackedSeconds\": %.3f,\n"
        "  \"bilateralHandTrackedSeconds\": %.3f,\n"
        "  \"travelAsymmetryIndex\": %.3f,\n"
        "  \"handSymmetryEvidenceSufficient\": %s,\n"
        "  \"bilateralSpatialTrackedSeconds\": %.3f,\n"
        "  \"bilateralSpatialSymmetry01\": %.3f,\n"
        "  \"bilateralSpatialEvidenceSufficient\": %s,\n"
        "  \"reachEnvelopeCoverage01\": %.3f,\n"
        "  \"reachDeadCellCount\": %u,\n"
        "  \"reachTrackedSeconds\": %.3f,\n"
        "  \"reachEvidenceSufficient\": %s,\n"
        "  \"reachMaxRadiusM\": %.17g,\n"
        "  \"reachMaxReferenceRatio\": %.17g,\n"
        "  \"reachCalibratedTrackedSeconds\": %.3f,\n"
        "  \"reachReferenceMinM\": %.17g,\n"
        "  \"reachReferenceMaxM\": %.17g,\n"
        "  \"reachCalibrationTransitions\": %u,\n"
        "  \"reachCalibrationSourceMask\": %u,\n"
        "  \"reachAmplitudeEvidenceSufficient\": %s,\n"
        "  \"crossBodyTrackedSeconds\": %.3f,\n"
        "  \"crossBodyReachSeconds\": %.3f,\n"
        "  \"crossBodyCoverage01\": %.3f,\n"
        "  \"crossBodyEvidenceSufficient\": %s,\n"
        "  \"flowSmoothness01\": %.3f,\n"
        "  \"flowSampleSeconds\": %.3f,\n"
        "  \"flowEvidenceSufficient\": %s,\n"
        "  \"stillnessSeconds\": %.3f,\n"
        "  \"peakHandSpeedMps\": %.3f,\n"
        "  \"jerkyPrompts\": %u,\n"
        "  \"offHandGuardTrackedSeconds\": %.3f,\n"
        "  \"offHandGuardRaisedSeconds\": %.3f,\n"
        "  \"offHandGuardCoverage01\": %.3f,\n"
        "  \"offHandGuardEvidenceSufficient\": %s\n"
        "}\n",
        kMovementSummarySchema,
        static_cast<unsigned long long>(recordingSessionId),
        kMovementDerivationRevision,
        kMovementDerivationRevisionName,
        kMovementObservationClockName,
        kMovementBodyFrameName,
        kReachDerivationModelName,
        kReachAmplitudeModelName,
        kBodyCalibrationProtocolName,
        kSymmetryDerivationModelName,
        kBilateralSpatialSymmetryModelName,
        kFlowDerivationModelName,
        ReachCoverage::kSectors,
        ReachCoverage::kBands,
        static_cast<double>(ReachCoverage::kVerdictSeconds),
        static_cast<double>(ReachCoverage::kVisitedSeconds),
        static_cast<double>(ReachCoverage::kMinReachM),
        static_cast<double>(ReachAmplitude::kMinVerdictSeconds),
        static_cast<double>(HandStepTracker::kMaxStepM),
        static_cast<double>(MovementCoverage::kMinTravelForAsymmetryM),
        static_cast<double>(MovementCoverage::kMinTrackedSecondsPerHandForAsymmetry),
        static_cast<double>(MovementCoverage::kMinBilateralTrackedSecondsForAsymmetry),
        static_cast<double>(BilateralSpatialSymmetry::kMinEvidenceSeconds),
        static_cast<double>(FlowQuality::kMinVerdictSeconds),
        static_cast<double>(FlowQuality::kEmaTauSeconds),
        static_cast<double>(MovementCoverage::kMinCrossBodyEvidenceSeconds),
        static_cast<double>(OffHandGuardCoverage::kMinEvidenceSeconds),
        s.frames, s.durationSeconds, s.overheadPrompts, s.lowGuardPrompts,
        s.sidewaysPrompts, s.crossBodyPrompts, s.offHandPrompts, s.handSymmetryPrompts,
        static_cast<double>(s.promptActiveSeconds),
        static_cast<double>(s.rightHandTravelM), static_cast<double>(s.leftHandTravelM),
        static_cast<double>(s.rightHandTrackedSeconds),
        static_cast<double>(s.leftHandTrackedSeconds),
        static_cast<double>(s.bilateralHandTrackedSeconds),
        static_cast<double>(s.travelAsymmetryIndex),
        s.handSymmetryEvidenceSufficient ? "true" : "false",
        static_cast<double>(s.bilateralSpatialTrackedSeconds),
        static_cast<double>(s.bilateralSpatialSymmetry01),
        s.bilateralSpatialEvidenceSufficient ? "true" : "false",
        static_cast<double>(s.reachEnvelopeCoverage01), s.reachDeadCellCount,
        static_cast<double>(s.reachTrackedSeconds),
        s.reachEvidenceSufficient ? "true" : "false",
        static_cast<double>(s.reachMaxRadiusM),
        static_cast<double>(s.reachMaxReferenceRatio),
        static_cast<double>(s.reachCalibratedTrackedSeconds),
        static_cast<double>(s.reachReferenceMinM),
        static_cast<double>(s.reachReferenceMaxM),
        s.reachCalibrationTransitions,
        static_cast<unsigned>(s.reachCalibrationSourceMask),
        s.reachAmplitudeEvidenceSufficient ? "true" : "false",
        static_cast<double>(s.crossBodyTrackedSeconds),
        static_cast<double>(s.crossBodyReachSeconds),
        static_cast<double>(s.crossBodyCoverage01),
        s.crossBodyEvidenceSufficient ? "true" : "false",
        static_cast<double>(s.flowSmoothness01), static_cast<double>(s.flowSampleSeconds),
        s.flowEvidenceSufficient ? "true" : "false",
        static_cast<double>(s.stillnessSeconds), static_cast<double>(s.peakHandSpeedMps),
        s.jerkyPrompts, static_cast<double>(s.offHandGuardTrackedSeconds),
        static_cast<double>(s.offHandGuardRaisedSeconds),
        static_cast<double>(s.offHandGuardCoverage01),
        s.offHandGuardEvidenceSufficient ? "true" : "false");
    if (ok) *ok = fit;
    return std::string(buf);
}

inline bool writeMovementSummary(const std::string& path, const MovementSummary& s,
                                 uint64_t recordingSessionId = 0) {
    bool fit = true;
    const std::string json = movementSummaryJson(s, &fit, recordingSessionId);
    if (!fit) return false;  // reject non-finite input or a truncated sidecar
    return writeSidecarText(path, json);
}

}  // namespace mdojo
