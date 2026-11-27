#pragma once

// FlowQuality — motion-quality analytics for the saber hand: HOW the player
// moves, where MovementCoverage/ReachCoverage answer WHERE. The first real
// measurement behind the vision's wellness pillar ("movement wellness ideas
// from yoga, qi gong, posture work, and meditation"): smooth, continuous
// arcs versus jerky stop-start corrections, plus deliberate stillness and
// the session's fastest swing.
//
// Position in the one-way flow (vision §9):
//     Raw Capture -> [THIS: Derived Analytics] -> Rules/Training -> ...
// Reads recorder truth (TrackingFrame) only; owns no gameplay state. Owned
// by MovementCoverage beside ReachCoverage (analytics owns analytics), so
// every game mode's summary carries the outcome and a future wellness mode
// (gameplay/wellness/FlowGuideMode.h is the intended consumer) can read the
// live index through MovementCoverage::flow() without new plumbing.
//
// EDUCATIONAL — the smoothness measure, in one paragraph: for any motion,
// the ratio of mean acceleration magnitude to mean speed has units of 1/s
// and behaves like the motion's "effective angular frequency" — a pure
// sinusoidal arc at angular rate w gives exactly |a|/|v| = w. Slow flowing
// sweeps sit around 2-3 rad/s; tremor, jitter, and stop-start corrections
// push the ratio an order of magnitude higher because acceleration scales
// with w^2 while speed scales with w. So: keep exponential moving averages
// of speed and acceleration magnitude (time constant kEmaTauSeconds), map
// their ratio linearly from kSmoothRadPerS..kJerkyRadPerS onto 1..0, and
// time-average that score over the moving part of the session. No FFT, no
// buffers — two EMAs and plain arithmetic.
//
// Performance contract: a few floats of state, no allocations, no
// transcendentals (charter §6). Deterministic: driven purely by dt +
// TrackingFrame, so a replay reproduces the identical summary. Honesty
// contract: smoothness is only a verdict when evidenceSufficient() says
// enough actual motion was observed — downstream readers consume that owner
// decision rather than reconstructing it from a structural zero value. A
// static session has no swing quality, good or bad.

#include <cmath>

#include <glm/glm.hpp>

#include "movement/HandStep.h"
#include "tracking/TrackingFrame.h"
#include "tracking/TrackingPoseMath.h"

namespace mdojo {

class FlowQuality {
public:
    // dt clamp: a hitch/pause must not manufacture a huge velocity.
    static constexpr float kMaxFrameDt = 0.1f;
    // Teleport boundary — one shared value, owned by the step tracker every
    // motion-truth consumer rides (movement/HandStep.h).
    static constexpr float kMaxHandStepM = HandStepTracker::kMaxStepM;
    // EMA time constant for speed/acceleration: long enough to bridge the
    // zero-speed instants at the end of every arc, short enough to follow a
    // drill change within a couple of seconds.
    static constexpr float kEmaTauSeconds = 1.5f;
    // Below this EMA speed the hand is not meaningfully swinging, so no
    // smoothness is sampled (the ratio degenerates as speed -> 0).
    static constexpr float kMinFlowSpeedMps = 0.15f;
    // Instantaneous speed below this counts as stillness — the deliberate
    // "hold" the meditation/posture side of the wellness pillar cares about.
    static constexpr float kStillSpeedMps = 0.05f;
    // The effective-frequency ratio (|a|ema / |v|ema, rad/s) mapped onto the
    // smoothness score: at or below kSmooth -> 1.0, at or above kJerky -> 0.
    // A relaxed full-arm sweep measures ~2-3; deliberate shakiness measures
    // 20+ (verified in tests/flow_quality_contract.cpp).
    static constexpr float kSmoothRadPerS = 3.0f;
    static constexpr float kJerkyRadPerS  = 25.0f;
    // Sampled motion below this is too little for a smoothness verdict;
    // readers (report_session.py) gate their coaching on the same value.
    static constexpr float kMinVerdictSeconds = 5.0f;

    // Advance one frame from recorder truth. The anchor/dropout/teleport
    // guards live in HandStepTracker (see its header); on any of the three
    // this layer additionally breaks its own VELOCITY chain — acceleration
    // across a gap would be fiction squared.
    void update(float dt, const TrackingFrame& frame) {
        dt = dt < 0.0f ? 0.0f : (dt > kMaxFrameDt ? kMaxFrameDt : dt);
        if (dt <= 0.0f) return;

        glm::vec3 step{0.0f};
        if (!m_steps.step(frame.rightControllerTracked,
                          posePosition(frame.rightControllerPose), step)) {
            m_havePrevVel = false;
            return;
        }

        const glm::vec3 vel = step / dt;
        const float speed = glm::length(vel);
        m_trackedSeconds += dt;
        if (speed < kStillSpeedMps) m_stillSeconds += dt;
        if (speed > m_peakSpeed) m_peakSpeed = speed;

        if (m_havePrevVel) {
            const float accelMag = glm::length(vel - m_prevVel) / dt;
            const float alpha = dt / (kEmaTauSeconds + dt);
            m_emaSpeed += alpha * (speed - m_emaSpeed);
            m_emaAccel += alpha * (accelMag - m_emaAccel);

            if (m_emaSpeed >= kMinFlowSpeedMps) {
                const float ratio = m_emaAccel / m_emaSpeed;  // rad/s-like
                const float score = 1.0f - glm::clamp(
                    (ratio - kSmoothRadPerS) / (kJerkyRadPerS - kSmoothRadPerS),
                    0.0f, 1.0f);
                m_flowScoreSeconds += score * dt;
                m_flowSampleSeconds += dt;
            }
        }
        m_prevVel = vel;
        m_havePrevVel = true;
    }

    // A source hand-off can retain valid poses while changing their coordinate
    // origin. Keep the session aggregate, but re-anchor the velocity chain so
    // neither speed nor acceleration is inferred across that provenance edge.
    void breakKinematicContinuity() {
        m_steps.invalidate();
        m_havePrevVel = false;
    }

    // Time-averaged smoothness over the moving part of the session, 1.0 =
    // pure flowing arcs, 0.0 = dominated by jitter/corrections. Only a
    // verdict when evidenceSufficient() is true — 0 otherwise, and readers
    // must consume the explicit evidence decision, not this value alone.
    float smoothness01() const {
        return m_flowSampleSeconds > 0.0f ? m_flowScoreSeconds / m_flowSampleSeconds
                                          : 0.0f;
    }
    float flowSampleSeconds() const { return m_flowSampleSeconds; }
    bool evidenceSufficient() const { return m_flowSampleSeconds >= kMinVerdictSeconds; }
    float stillSeconds() const { return m_stillSeconds; }
    float peakSpeedMps() const { return m_peakSpeed; }
    float trackedSeconds() const { return m_trackedSeconds; }

private:
    HandStepTracker m_steps;
    glm::vec3 m_prevVel{0.0f};
    bool  m_havePrevVel = false;
    float m_emaSpeed = 0.0f;
    float m_emaAccel = 0.0f;
    float m_flowScoreSeconds  = 0.0f;
    float m_flowSampleSeconds = 0.0f;
    float m_stillSeconds   = 0.0f;
    float m_peakSpeed      = 0.0f;
    float m_trackedSeconds = 0.0f;
};

}  // namespace mdojo
