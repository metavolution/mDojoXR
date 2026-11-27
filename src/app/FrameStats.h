#pragma once

// Frame-time statistics for the desktop preview loop.
//
// Charter §6: the renderer should be easy to profile, with no per-frame heap
// allocations in the hot path. This is the smallest instrument that satisfies
// both: a fixed-bucket histogram (0.25 ms buckets up to 60 ms + overflow),
// O(1) per frame, percentiles walked once at exit. Header-only and clock-free
// (callers feed wall-clock deltas), so a contract test can validate the
// percentile math with synthetic frames.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "mgfx/vk/FrameTiming.h"

namespace mdojo {

class FrameStats {
public:
    static constexpr double kBucketMs   = 0.25;
    static constexpr std::size_t kBuckets = 241;  // [0..60ms) + overflow bucket

    void addFrame(double dtSeconds) {
        // Host clocks normally provide small finite deltas, but profiling must
        // never turn a broken timer sample into an invalid integer conversion
        // or poison all later averages with NaN/Inf.
        if (!std::isfinite(dtSeconds) || dtSeconds < 0.0) return;
        const double ms = dtSeconds * 1000.0;
        if (!std::isfinite(ms)) return;
        // Avoid converting an arbitrarily large finite value to size_t. Every
        // value at or past the bounded histogram range belongs in overflow.
        const auto bucket = ms >= kBucketMs * static_cast<double>(kBuckets - 1)
            ? kBuckets - 1
            : static_cast<std::size_t>(ms / kBucketMs);
        increment(m_counts[bucket]);
        increment(m_frames);
        m_totalMs = m_totalMs <= std::numeric_limits<double>::max() - ms
            ? m_totalMs + ms
            : std::numeric_limits<double>::max();
        m_maxMs   = std::max(m_maxMs, ms);
    }

    std::uint32_t frames() const { return m_frames; }
    double        maxMs() const { return m_maxMs; }
    double        averageMs() const { return m_frames ? m_totalMs / m_frames : 0.0; }

    // p in (0,100]. Returns the upper edge of the bucket holding the p-th
    // percentile frame (overflow bucket reports the exact observed max).
    double percentileMs(double p) const {
        if (m_frames == 0) return 0.0;
        const auto rank = static_cast<std::uint64_t>(
            std::clamp(p, 0.0, 100.0) / 100.0 * m_frames + 0.5);
        std::uint64_t seen = 0;
        for (std::size_t i = 0; i < kBuckets; ++i) {
            seen += m_counts[i];
            if (seen >= rank) {
                return i == kBuckets - 1 ? m_maxMs
                                         : static_cast<double>(i + 1) * kBucketMs;
            }
        }
        return m_maxMs;
    }

private:
    static void increment(std::uint32_t& value) noexcept {
        if (value != std::numeric_limits<std::uint32_t>::max()) ++value;
    }

    std::array<std::uint32_t, kBuckets> m_counts{};
    std::uint32_t m_frames  = 0;
    double        m_totalMs = 0.0;
    double        m_maxMs   = 0.0;
};

// A submitted frame is a stricter subset of host steps. The caller resolves
// presentation-specific outcome semantics at the mGFX boundary and passes a
// plain fact here, which keeps this fixed-storage profiling utility independent
// of Vulkan types and prevents submission from being mistaken for presentation
// confirmation.
class SubmittedFrameStats {
public:
    void observe(bool submitted, double hostStepSeconds) {
        if (submitted) m_stats.addFrame(hostStepSeconds);
    }

    [[nodiscard]] const FrameStats& stats() const noexcept { return m_stats; }

private:
    FrameStats m_stats;
};

// Per-phase companion to SubmittedFrameStats. FrameLoop publishes an
// immutable timing sample; this app-owned observer only aggregates it for the
// final desktop receipt. Tracking, gameplay, persistence, and render policy
// never consume this diagnostic data.
class SubmittedFramePhaseStats {
public:
    void observe(bool submitted, const mgfx::vk::FrameTimingSample& sample) {
        if (!submitted || !sample.sampled || !sample.submitted) return;
        // A post-submit fault has useful attempt evidence, but its phases must
        // not masquerade as an ordinary completed submitted frame.
        if (sample.attempted && (!sample.outcomeKnown || sample.interrupted ||
                mgfx::vk::frameOutcomeRequiresHostRecovery(sample.outcome))) return;
        const auto add = [&](FrameStats& stats, mgfx::vk::FrameCpuPhase phase,
                             double seconds) {
            // Coarse-only caller samples retain their existing contract; a
            // renderer attempt requires evidence that this phase was reached.
            if (!sample.attempted || sample.phase(phase).complete()) stats.addFrame(seconds);
        };
        add(m_fenceWait, mgfx::vk::FrameCpuPhase::FenceWait, sample.fenceWaitSeconds);
        add(m_acquire, mgfx::vk::FrameCpuPhase::TransportAcquire, sample.acquireSeconds);
        add(m_prepare, mgfx::vk::FrameCpuPhase::CommandBegin, sample.prepareSeconds);
        add(m_record, mgfx::vk::FrameCpuPhase::RecordCallback, sample.recordSeconds);
        add(m_submit, mgfx::vk::FrameCpuPhase::QueueSubmit, sample.submitSeconds);
        add(m_present, mgfx::vk::FrameCpuPhase::TransportPresent, sample.presentSeconds);
        for (std::size_t i = 0; i < sample.phases.size(); ++i) {
            if (sample.phases[i].complete()) {
                m_phases[i].addFrame(sample.phases[i].seconds);
            }
        }
    }

    [[nodiscard]] const FrameStats& fenceWait() const noexcept { return m_fenceWait; }
    [[nodiscard]] const FrameStats& acquire() const noexcept { return m_acquire; }
    [[nodiscard]] const FrameStats& prepare() const noexcept { return m_prepare; }
    [[nodiscard]] const FrameStats& record() const noexcept { return m_record; }
    [[nodiscard]] const FrameStats& submit() const noexcept { return m_submit; }
    [[nodiscard]] const FrameStats& present() const noexcept { return m_present; }
    [[nodiscard]] const FrameStats& phase(mgfx::vk::FrameCpuPhase phase) const noexcept {
        return m_phases[static_cast<std::size_t>(phase)];
    }

private:
    FrameStats m_fenceWait;
    FrameStats m_acquire;
    FrameStats m_prepare;
    FrameStats m_record;
    FrameStats m_submit;
    FrameStats m_present;
    std::array<FrameStats, mgfx::vk::kFrameCpuPhaseCount> m_phases{};
};

enum class FrameAttemptCpuCategory : std::uint8_t {
    Submitted,
    Skipped,
    Recovery,
    Interrupted,
    Count,
};

enum class HostPresentationOperation : std::uint8_t {
    QualityReplacement,
    Recovery,
    XrFrameBegin,
    Count,
};

// Separate series prevent a delayed High sample from entering a Low or resized
// workload distribution. The host device ID disambiguates reconstructed loops.
// Finite series storage deliberately drops excess generations instead of growth
// or merging incomparable workloads. All reporting happens after the run.
class RetiredGpuTimingStats {
public:
    static constexpr std::size_t kMaxSeries = 8;
    struct Series {
        std::uint64_t device = 0;
        mgfx::vk::GpuTimingIdentity identity{};
        std::uint64_t lastSubmission = 0;
        FrameStats durations{};
        std::uint32_t unavailable = 0;
    };

    void observe(const mgfx::vk::GpuTimingSample& sample,
                 std::uint64_t device) noexcept {
        if (!sample.retired || sample.identity.submission == 0) return;
        for (std::size_t i = 0; i < m_seriesCount; ++i) {
            auto& series = m_series[i];
            if (series.device == device && sameWorkload(series.identity, sample.identity)) {
                append(series, sample);
                return;
            }
        }
        if (m_seriesCount == kMaxSeries) {
            increment(m_dropped);
            return;
        }
        auto& series = m_series[m_seriesCount++];
        series.device = device;
        series.identity = sample.identity;
        append(series, sample);
    }

    [[nodiscard]] std::size_t seriesCount() const noexcept { return m_seriesCount; }
    [[nodiscard]] const Series& series(std::size_t index) const noexcept { return m_series[index]; }
    [[nodiscard]] std::uint32_t dropped() const noexcept { return m_dropped; }

private:
    static bool sameWorkload(const mgfx::vk::GpuTimingIdentity& a,
                             const mgfx::vk::GpuTimingIdentity& b) noexcept {
        return a.workload == b.workload && a.presentation == b.presentation &&
               a.width == b.width && a.height == b.height;
    }
    static void increment(std::uint32_t& value) noexcept {
        if (value != UINT32_MAX) ++value;
    }
    static void append(Series& series, const mgfx::vk::GpuTimingSample& sample) noexcept {
        if (sample.identity.submission <= series.lastSubmission) return;
        series.lastSubmission = sample.identity.submission;
        if (!sample.available || !std::isfinite(sample.seconds) || sample.seconds < 0.0 ||
            !std::isfinite(sample.seconds * 1000.0)) {
            increment(series.unavailable);
            return;
        }
        series.durations.addFrame(sample.seconds);
    }
    std::array<Series, kMaxSeries> m_series{};
    std::size_t m_seriesCount = 0;
    std::uint32_t m_dropped = 0;
};

// These totals describe renderer attempts and individual host service calls,
// not simulation cadence. Skip/recovery costs never enter the normal-frame
// distribution. A missing observation contributes no zero-duration sample.
class FrameAttemptTimingStats {
public:
    void observe(const mgfx::vk::FrameTimingSample& sample,
                 std::uint64_t deviceGeneration = 0) noexcept {
        if (!sample.attempted) return;
        // GPU retirement may precede a current transport skip or CPU exception.
        // Its validity is independent of this attempt's submission/disposition.
        m_gpu.observe(sample.retiredGpu, deviceGeneration);
        m_gpuStatus = sample.gpuTimingStatus;
        increment(m_attempts);
        if (sample.commandsRecorded) increment(m_recorded);
        if (sample.submitted) increment(m_submitted);
        if (sample.interrupted) increment(m_interrupted);
        if (!sample.sampled || (!sample.outcomeKnown && !sample.interrupted)) return;
        auto category = FrameAttemptCpuCategory::Skipped;
        if (sample.interrupted) {
            category = FrameAttemptCpuCategory::Interrupted;
        } else if (mgfx::vk::frameOutcomeRequiresHostRecovery(sample.outcome)) {
            category = FrameAttemptCpuCategory::Recovery;
        } else if (sample.submitted) {
            category = FrameAttemptCpuCategory::Submitted;
        }
        m_totals[static_cast<std::size_t>(category)].addFrame(sample.attemptSeconds);
    }

    void observeHostOperation(HostPresentationOperation operation,
                             const mgfx::vk::FramePhaseTiming& timing) noexcept {
        if (timing.entered == 0) return;
        const auto index = static_cast<std::size_t>(operation);
        if (timing.complete()) m_hostOperations[index].addFrame(timing.seconds);
        else increment(m_hostInterrupted[index]);
    }

    [[nodiscard]] std::uint32_t attempts() const noexcept { return m_attempts; }
    [[nodiscard]] std::uint32_t recorded() const noexcept { return m_recorded; }
    [[nodiscard]] std::uint32_t submitted() const noexcept { return m_submitted; }
    [[nodiscard]] std::uint32_t interrupted() const noexcept { return m_interrupted; }
    [[nodiscard]] const RetiredGpuTimingStats& gpu() const noexcept { return m_gpu; }
    [[nodiscard]] mgfx::vk::GpuTimingStatus gpuStatus() const noexcept { return m_gpuStatus; }
    [[nodiscard]] const FrameStats& total(FrameAttemptCpuCategory category) const noexcept {
        return m_totals[static_cast<std::size_t>(category)];
    }
    [[nodiscard]] const FrameStats& hostOperation(HostPresentationOperation operation) const noexcept {
        return m_hostOperations[static_cast<std::size_t>(operation)];
    }
    [[nodiscard]] std::uint32_t hostInterrupted(HostPresentationOperation operation) const noexcept {
        return m_hostInterrupted[static_cast<std::size_t>(operation)];
    }

private:
    static void increment(std::uint32_t& value) noexcept {
        if (value != std::numeric_limits<std::uint32_t>::max()) ++value;
    }

    std::uint32_t m_attempts = 0;
    std::uint32_t m_recorded = 0;
    std::uint32_t m_submitted = 0;
    std::uint32_t m_interrupted = 0;
    RetiredGpuTimingStats m_gpu{};
    mgfx::vk::GpuTimingStatus m_gpuStatus = mgfx::vk::GpuTimingStatus::Disabled;
    std::array<FrameStats, static_cast<std::size_t>(FrameAttemptCpuCategory::Count)> m_totals{};
    std::array<FrameStats, static_cast<std::size_t>(HostPresentationOperation::Count)> m_hostOperations{};
    std::array<std::uint32_t, static_cast<std::size_t>(HostPresentationOperation::Count)> m_hostInterrupted{};
};

// Reuse the core's opt-in CPU clock for service work outside the renderer
// attempt. This scope owns only one stack measurement and a borrowed histogram.
class HostPresentationTimingScope {
public:
    HostPresentationTimingScope(FrameAttemptTimingStats& stats,
                                HostPresentationOperation operation) noexcept
        : m_stats(&stats), m_operation(operation),
          m_scope(mgfx::vk::frameTimingDiagnosticsEnabled() ? &m_timing : nullptr) {}
    ~HostPresentationTimingScope() noexcept { finish(); }
    HostPresentationTimingScope(const HostPresentationTimingScope&) = delete;
    HostPresentationTimingScope& operator=(const HostPresentationTimingScope&) = delete;

    void finish() noexcept {
        if (!m_stats) return;
        m_scope.finish();
        m_stats->observeHostOperation(m_operation, m_timing);
        m_stats = nullptr;
    }

private:
    FrameAttemptTimingStats* m_stats;
    HostPresentationOperation m_operation;
    mgfx::vk::FramePhaseTiming m_timing{};
    mgfx::vk::FramePhaseScope m_scope;
};

}  // namespace mdojo
