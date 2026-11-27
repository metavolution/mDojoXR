#pragma once

// Explicit live-XR reach-reference acquisition.
//
// The state machine deliberately does not infer a calibration from movement
// extrema. The user opts in, holds the right Secondary/B control while adopting
// the protocol-v1 comfortable full-reach pose, and releases to commit a stable
// mean head->right-grip radius. Tracking/control dropouts cancel the current
// attempt rather than being interpreted as a release. A missing observation
// interval likewise cannot prove that the gesture remained held or stable.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "tracking/BodyCalibration.h"
#include "xr/XRTrackingSource.h"

namespace mdojo {

struct GuidedReachCalibrationSummary {
    bool enabled = false;
    uint32_t attempts = 0;
    uint32_t commits = 0;
    uint32_t interruptions = 0;
    float lastReferenceM = 0.0f;
};

// Read-only operator/presentation projection of the acquisition protocol.
//
// This is deliberately richer than GuidedReachCalibrationSummary: the summary
// is durable run provenance, while this value explains what the *current live
// protocol* is waiting for.  Nothing outside GuidedReachCalibration can commit
// or reject an attempt by mutating this view.
enum class GuidedReachCalibrationPhase : uint8_t {
    Disabled,
    Unavailable,  // live head/right poses or the explicit Secondary action are unavailable
    Armed,        // observable and waiting for the user to hold Secondary/B
    Sampling,     // the explicit gesture is held and radii are being accumulated
    Rejected,     // most recent completed attempt was rejected; hold again to retry
    Committed,    // most recent completed attempt produced the active reference
};

enum class GuidedReachCalibrationOutcome : uint8_t {
    None,
    Rejected,
    Committed,
};

enum class GuidedReachCalibrationRejection : uint8_t {
    None,
    TrackingUnavailable,
    InvalidRadius,
    HoldTooShort,
    HoldTooLong,
    Unstable,
};

struct GuidedReachCalibrationState {
    GuidedReachCalibrationPhase phase = GuidedReachCalibrationPhase::Disabled;
    GuidedReachCalibrationOutcome lastOutcome = GuidedReachCalibrationOutcome::None;
    GuidedReachCalibrationRejection rejection = GuidedReachCalibrationRejection::None;

    // Increments exactly when an attempt reaches a terminal outcome.  A
    // presentation adapter can acknowledge a commit/rejection once without
    // relying on wall-clock timing or changing calibration authority.
    uint32_t outcomeRevision = 0;

    uint32_t activeAttempt = 0;
    uint32_t sampleCount = 0;
    float holdSeconds = 0.0f;
    float minimumHoldProgress = 0.0f;  // [0,1] relative to kMinHoldSeconds
    float stabilityRangeM = 0.0f;
    float candidateReferenceM = 0.0f;
    float lastCommittedReferenceM = 0.0f;
    bool stableSoFar = true;
};

class GuidedReachCalibration {
public:
    static constexpr double kMinHoldSeconds = 1.0;
    static constexpr double kMaxHoldSeconds = 8.0;
    // Match the generous session observation envelope without depending on the
    // app clock: acquisition occurs before the authoritative session step.
    static constexpr double kMaxObservationGapSeconds = 0.1;
    // A comfortable reference pose should be held reasonably still. We use the
    // range of measured radii, not anatomical assumptions.
    static constexpr float kMaxRangeM = 0.08f;

    explicit GuidedReachCalibration(bool enabled = false) : m_enabled(enabled) {
        m_state.phase = enabled ? GuidedReachCalibrationPhase::Unavailable
                                : GuidedReachCalibrationPhase::Disabled;
    }

    // Returns a new explicit calibration only when a valid held gesture is
    // released. `secondaryAvailable` is separate from button state so an
    // unbound/inactive action cannot masquerade as a release.
    [[nodiscard]] BodyCalibration observe(double appTimeSeconds, const XRSample& sample,
                                          bool secondaryAvailable, bool secondaryPressed) {
        if (!m_enabled) return {};
        const double observationGap = appTimeSeconds - m_lastHoldSampleTime;
        if (!std::isfinite(appTimeSeconds) ||
            (m_holding && !(observationGap > 0.0 &&
                            observationGap <= kMaxObservationGapSeconds))) {
            // Two endpoints across missing time cannot establish a held pose.
            // Return after interruption so this sample cannot also release or
            // restart the canceled attempt. TrackingPipeline stages this whole
            // value until canonical validation, including the timestamp below.
            interrupt(GuidedReachCalibrationRejection::TrackingUnavailable);
            return {};
        }
        const bool observable = sample.headTracked && sample.rightTracked &&
                                secondaryAvailable;
        if (!observable) {
            interrupt(GuidedReachCalibrationRejection::TrackingUnavailable);
            return {};
        }

        const float dx = sample.rightPose.position[0] - sample.head.position[0];
        const float dy = sample.rightPose.position[1] - sample.head.position[1];
        const float dz = sample.rightPose.position[2] - sample.head.position[2];
        const float radius = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!std::isfinite(radius) || radius <= 0.0f) {
            interrupt(GuidedReachCalibrationRejection::InvalidRadius);
            return {};
        }

        if (secondaryPressed) {
            if (!m_holding) {
                m_holding = true;
                ++m_summary.attempts;
                m_startTime = appTimeSeconds;
                m_sampleCount = 0;
                m_sumRadius = 0.0;
                m_minRadius = radius;
                m_maxRadius = radius;
            }
            m_sumRadius += radius;
            ++m_sampleCount;
            m_lastHoldSampleTime = appTimeSeconds;
            m_minRadius = std::min(m_minRadius, radius);
            m_maxRadius = std::max(m_maxRadius, radius);
            updateSamplingState(appTimeSeconds);
            return {};
        }

        if (!m_holding) {
            restoreIdlePhase();
            return {};
        }
        const double heldSeconds = appTimeSeconds - m_startTime;
        const bool stable = m_sampleCount > 1 && (m_maxRadius - m_minRadius) <= kMaxRangeM;
        const bool durationOk = heldSeconds >= kMinHoldSeconds && heldSeconds <= kMaxHoldSeconds;
        BodyCalibration result{};
        if (stable && durationOk) {
            const float mean = static_cast<float>(m_sumRadius / static_cast<double>(m_sampleCount));
            result = makeReachReferenceCalibration(mean, BodyCalibrationSource::UserMeasured);
            if (reachReferenceAvailable(result)) {
                ++m_summary.commits;
                m_summary.lastReferenceM = mean;
                finishAttempt(GuidedReachCalibrationOutcome::Committed,
                              GuidedReachCalibrationRejection::None);
            } else {
                finishAttempt(GuidedReachCalibrationOutcome::Rejected,
                              GuidedReachCalibrationRejection::InvalidRadius);
            }
        } else {
            ++m_summary.interruptions;
            finishAttempt(GuidedReachCalibrationOutcome::Rejected,
                          rejectionFor(heldSeconds, stable));
        }
        resetHold();
        return result;
    }

    void interrupt(
        GuidedReachCalibrationRejection reason =
            GuidedReachCalibrationRejection::TrackingUnavailable) noexcept {
        if (!m_enabled) return;
        if (m_holding) {
            ++m_summary.interruptions;
            finishAttempt(GuidedReachCalibrationOutcome::Rejected, reason);
        }
        resetHold();
        // The current observation cannot run the acquisition protocol.  Keep
        // the terminal outcome separately so audio/review can still explain
        // why the active attempt ended.
        m_state.phase = GuidedReachCalibrationPhase::Unavailable;
        // `rejection` describes the last terminal calibration attempt, not mere
        // source availability. Preserve it only when a real attempt was
        // rejected; a passive tracking dropout is represented by Unavailable.
        if (m_state.lastOutcome != GuidedReachCalibrationOutcome::Rejected) {
            m_state.rejection = GuidedReachCalibrationRejection::None;
        }
    }

    [[nodiscard]] GuidedReachCalibrationSummary summary() const noexcept {
        GuidedReachCalibrationSummary out = m_summary;
        out.enabled = m_enabled;
        return out;
    }

    [[nodiscard]] GuidedReachCalibrationState state() const noexcept {
        GuidedReachCalibrationState out = m_state;
        out.lastCommittedReferenceM = m_summary.lastReferenceM;
        return out;
    }

private:
    [[nodiscard]] GuidedReachCalibrationPhase idlePhase() const noexcept {
        switch (m_state.lastOutcome) {
            case GuidedReachCalibrationOutcome::Committed:
                return GuidedReachCalibrationPhase::Committed;
            case GuidedReachCalibrationOutcome::Rejected:
                return GuidedReachCalibrationPhase::Rejected;
            case GuidedReachCalibrationOutcome::None:
                return GuidedReachCalibrationPhase::Armed;
        }
        return GuidedReachCalibrationPhase::Armed;
    }

    void restoreIdlePhase() noexcept {
        m_state.phase = idlePhase();
        m_state.activeAttempt = 0;
        m_state.sampleCount = 0;
        m_state.holdSeconds = 0.0f;
        m_state.minimumHoldProgress = 0.0f;
        m_state.stabilityRangeM = 0.0f;
        m_state.candidateReferenceM = 0.0f;
        m_state.stableSoFar = true;
        if (m_state.lastOutcome != GuidedReachCalibrationOutcome::Rejected) {
            m_state.rejection = GuidedReachCalibrationRejection::None;
        }
    }

    void updateSamplingState(double appTimeSeconds) noexcept {
        const double holdSeconds = std::max(0.0, appTimeSeconds - m_startTime);
        const float range = std::max(0.0f, m_maxRadius - m_minRadius);
        m_state.phase = GuidedReachCalibrationPhase::Sampling;
        m_state.rejection = GuidedReachCalibrationRejection::None;
        m_state.activeAttempt = m_summary.attempts;
        m_state.sampleCount = m_sampleCount;
        m_state.holdSeconds = static_cast<float>(holdSeconds);
        m_state.minimumHoldProgress = static_cast<float>(
            std::clamp(holdSeconds / kMinHoldSeconds, 0.0, 1.0));
        m_state.stabilityRangeM = range;
        m_state.candidateReferenceM = m_sampleCount > 0
            ? static_cast<float>(m_sumRadius / static_cast<double>(m_sampleCount))
            : 0.0f;
        m_state.stableSoFar = range <= kMaxRangeM;
    }

    [[nodiscard]] static GuidedReachCalibrationRejection rejectionFor(
        double heldSeconds, bool stable) noexcept {
        if (heldSeconds < kMinHoldSeconds) {
            return GuidedReachCalibrationRejection::HoldTooShort;
        }
        if (heldSeconds > kMaxHoldSeconds) {
            return GuidedReachCalibrationRejection::HoldTooLong;
        }
        if (!stable) return GuidedReachCalibrationRejection::Unstable;
        return GuidedReachCalibrationRejection::InvalidRadius;
    }

    void finishAttempt(GuidedReachCalibrationOutcome outcome,
                       GuidedReachCalibrationRejection rejection) noexcept {
        m_state.lastOutcome = outcome;
        m_state.rejection = rejection;
        ++m_state.outcomeRevision;
        m_state.phase = outcome == GuidedReachCalibrationOutcome::Committed
            ? GuidedReachCalibrationPhase::Committed
            : GuidedReachCalibrationPhase::Rejected;
        m_state.activeAttempt = m_summary.attempts;
    }

    void resetHold() noexcept {
        m_holding = false;
        m_startTime = 0.0;
        m_lastHoldSampleTime = 0.0;
        m_sampleCount = 0;
        m_sumRadius = 0.0;
        m_minRadius = 0.0f;
        m_maxRadius = 0.0f;
    }

    bool m_enabled = false;
    bool m_holding = false;
    double m_startTime = 0.0;
    double m_lastHoldSampleTime = 0.0;
    uint32_t m_sampleCount = 0;
    double m_sumRadius = 0.0;
    float m_minRadius = 0.0f;
    float m_maxRadius = 0.0f;
    GuidedReachCalibrationSummary m_summary{};
    GuidedReachCalibrationState m_state{};
};

}  // namespace mdojo
