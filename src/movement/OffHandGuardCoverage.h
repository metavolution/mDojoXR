#pragma once

// OffHandGuardCoverage — one focused derived-analytics component for the
// posture/balance half of the wellness loop.  It consumes only canonical
// tracking frames and returns an evidence-gated ratio; gameplay, rendering,
// and persistence remain consumers rather than authorities.

#include <algorithm>

#include "tracking/BodyPosture.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

struct OffHandGuardCoverageSummary {
    float trackedSeconds = 0.0f;
    float raisedSeconds  = 0.0f;
    float coverage01     = 0.0f;
    // This is analytics truth, not a review-tool inference: consumers must
    // use it to decide whether coverage01 is a meaningful verdict.
    bool evidenceSufficient = false;
};

class OffHandGuardCoverage {
public:
    // Match the other live analytics: a hitch must not turn one pose sample
    // into minutes of posture evidence, and a short observation is not a
    // verdict about how the player used their off-hand.
    static constexpr float kMaxFrameDt = 0.1f;
    static constexpr float kMinEvidenceSeconds = 5.0f;

    void update(float dt, const TrackingFrame& frame) {
        const bool observable = frame.headsetTracked && frame.leftControllerTracked;
        const bool observedInterval = observable && m_previousObservable;
        m_previousObservable = observable;
        dt = std::clamp(dt, 0.0f, kMaxFrameDt);
        if (dt <= 0.0f || !observedInterval) return;

        m_trackedSeconds += dt;
        if (BodyPosture::offHandGuardRaised(frame)) m_raisedSeconds += dt;
    }

    void breakKinematicContinuity() noexcept { m_previousObservable = false; }

    OffHandGuardCoverageSummary summary() const {
        OffHandGuardCoverageSummary out;
        out.trackedSeconds = m_trackedSeconds;
        out.raisedSeconds  = m_raisedSeconds;
        out.evidenceSufficient = m_trackedSeconds >= kMinEvidenceSeconds;
        if (out.evidenceSufficient) {
            out.coverage01 = m_raisedSeconds / m_trackedSeconds;
        }
        return out;
    }

private:
    float m_trackedSeconds = 0.0f;
    float m_raisedSeconds  = 0.0f;
    bool m_previousObservable = false;
};

}  // namespace mdojo
