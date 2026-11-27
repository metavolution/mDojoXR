#pragma once

// RunStepClock — one small authority for host-local monotonic session time and
// accepted-step cadence diagnostics.
//
// Desktop and Quest both need the same two notions:
//   1. a monotonic process-local source time to offer SessionExecution; and
//   2. spacing between *accepted* authoritative steps for host diagnostics.
//
// Keep those notions together so hosts cannot accidentally report a paused,
// rejected, or terminal capture attempt as a completed-step cadence sample.
// The clock never advances gameplay by itself; SessionExecution remains the
// only owner of canonical capture -> continuity -> SessionRuntime::step().

#include <algorithm>
#include <chrono>
#include <cmath>

namespace mdojo {

struct RunStepClockSample {
    double sourceTimeSeconds = 0.0;
    double secondsSincePreviousAccepted = 0.0;
    bool hasPreviousAccepted = false;
};

class RunStepClock {
public:
    RunStepClock() = default;

    // Sample time before attempting SessionExecution::advance(). The sample is
    // intentionally tentative: call accept() only after a CompletedStep exists.
    [[nodiscard]] RunStepClockSample sample() const noexcept {
        const double sourceTime = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - m_startedAt).count();
        const double finiteSourceTime = std::isfinite(sourceTime)
            ? std::max(0.0, sourceTime)
            : 0.0;

        RunStepClockSample result;
        result.sourceTimeSeconds = finiteSourceTime;
        result.hasPreviousAccepted = m_hasAccepted;
        if (m_hasAccepted) {
            result.secondsSincePreviousAccepted = std::max(
                0.0, finiteSourceTime - m_lastAcceptedSourceTimeSeconds);
        }
        return result;
    }

    // Commit cadence only for an authoritative CompletedStep. Tracking failure,
    // replay EOF without a sample, and XR presentation suspension never call
    // this function, so diagnostic cadence means what its name says.
    void accept(const RunStepClockSample& sample) noexcept {
        if (!std::isfinite(sample.sourceTimeSeconds)) return;
        m_lastAcceptedSourceTimeSeconds = std::max(0.0, sample.sourceTimeSeconds);
        m_hasAccepted = true;
    }

private:
    std::chrono::steady_clock::time_point m_startedAt =
        std::chrono::steady_clock::now();
    double m_lastAcceptedSourceTimeSeconds = 0.0;
    bool m_hasAccepted = false;
};

}  // namespace mdojo
