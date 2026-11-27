#pragma once

// SimulationClock — one fault-tolerant timing policy at the composition
// boundary. Tracking frames retain their exact source timestamp for recorder
// truth; the app keeps the last monotonic source time for session duration,
// while gameplay receives a bounded non-negative step. A desktop stall, source
// glitch, or malformed replay gap therefore cannot make one update simulate
// seconds of combat at once. Pose-delta analytics receive a second, stricter
// continuity result: a missing/zero/long sample interval advances no movement
// observation and explicitly breaks kinematic history.
// Clock-owned state publishes only after elapsed arithmetic and every candidate
// total remain finite; an unavailable interval pauses time and breaks history.

#include <algorithm>
#include <cmath>

namespace mdojo {

class SimulationClock {
public:
    struct AdvanceResult {
        // Gameplay/rules may advance by at most kMaxStepSeconds.
        float rulesDeltaSeconds = 0.0f;
        // Pose-delta analytics may advance only across a genuinely continuous
        // source interval. A long capture gap is missing observation, not a
        // slow/fast physical movement that can be reconstructed from two ends.
        float continuousSampleDeltaSeconds = 0.0f;
        bool kinematicContinuityBroken = false;
    };

    struct Snapshot {
        double sourceElapsedSeconds = 0.0;
        double rulesElapsedSeconds = 0.0;
        double skippedSourceSeconds = 0.0;
    };

    // A tenth of a second is deliberately generous for normal desktop/XR
    // pacing, but prevents one delayed frame from becoming a multi-second
    // rules/analytics jump. TrackingFrame::appTimeSeconds remains untouched.
    static constexpr double kMaxStepSeconds = 0.1;
    // A derivative across a larger source-time hole is not trustworthy. Keep
    // this equal to the generous rules cap for now: ordinary desktop/XR frame
    // intervals pass unchanged; stalls become explicit continuity boundaries.
    static constexpr double kMaxContinuousSampleGapSeconds = kMaxStepSeconds;

    AdvanceResult advance(double sourceTimeSeconds) {
        AdvanceResult result;
        if (!std::isfinite(sourceTimeSeconds)) {
            // Keep the last truthful time and pause simulation. The input
            // source remains responsible for surfacing its own diagnostics;
            // a pose at an unavailable time cannot extend kinematic history.
            return {.kinematicContinuityBroken = true};
        }
        if (!m_hasSample) {
            m_lastSourceTimeSeconds = sourceTimeSeconds;
            m_hasSample = true;
            return result;
        }

        const double elapsed = sourceTimeSeconds - m_lastSourceTimeSeconds;
        if (!std::isfinite(elapsed) || elapsed < 0.0) {
            // Tracking/replay data remains inspectable in its original frame,
            // but simulation and session duration must not time-travel.
            // Two finite endpoints can still have an overflowing difference.
            return {.kinematicContinuityBroken = true};
        }
        const double rulesStep = std::clamp(elapsed, 0.0, kMaxStepSeconds);
        const Snapshot candidate{
            .sourceElapsedSeconds = m_snapshot.sourceElapsedSeconds + elapsed,
            .rulesElapsedSeconds = m_snapshot.rulesElapsedSeconds + rulesStep,
            .skippedSourceSeconds = m_snapshot.skippedSourceSeconds + (elapsed - rulesStep),
        };
        if (!std::isfinite(candidate.sourceElapsedSeconds) ||
            !std::isfinite(candidate.rulesElapsedSeconds) ||
            !std::isfinite(candidate.skippedSourceSeconds)) {
            // Admit the entire timing update before publishing any of it.
            // Keeping the old origin also prevents a rejected interval from
            // silently disappearing from a later representable advance.
            return {.kinematicContinuityBroken = true};
        }

        m_lastSourceTimeSeconds = sourceTimeSeconds;
        m_snapshot = candidate;

        result.rulesDeltaSeconds = static_cast<float>(rulesStep);
        if (elapsed > 0.0 && elapsed <= kMaxContinuousSampleGapSeconds) {
            result.continuousSampleDeltaSeconds = static_cast<float>(elapsed);
        } else {
            // A second sample with no source-time separation cannot support a
            // physical derivative any more than a long missing interval can.
            result.kinematicContinuityBroken = true;
        }
        return result;
    }

    // The app-facing session time is elapsed capture time, never an absolute
    // source epoch and never the clamped rules integral. Rules receive the
    // return value of advance(); persistence can retain all three facts below.
    double timeSeconds() const { return m_snapshot.sourceElapsedSeconds; }
    const Snapshot& snapshot() const { return m_snapshot; }

private:
    double m_lastSourceTimeSeconds = 0.0;
    Snapshot m_snapshot;
    bool m_hasSample = false;
};

}  // namespace mdojo
