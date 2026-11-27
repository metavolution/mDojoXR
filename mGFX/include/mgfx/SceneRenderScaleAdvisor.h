#pragma once

#include "mgfx/PresentationExtentPolicy.h"
#include "mgfx/RenderTelemetry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace mgfx {

// Optional, application-owned policy. Completed GPU timings can suggest a
// scene-scale request; this object never changes renderer state or cadence.
// Graph time excludes presentation and work outside the timed render graph, so
// the application must choose a budget with appropriate headroom.
class SceneRenderScaleAdvisor final {
public:
    enum class Status : std::uint8_t {
        AwaitingSample, InvalidSubmissionBoundary, InvalidContext, ContextChanged,
        Suspended, DuplicateSample, BeforeSubmissionCutoff, InvalidSample,
        Cooldown, Collecting, Recovering, WithinBudget, AtScaleLimit, ScaleDown, ScaleUp,
        WorkloadChanged
    };

    // Diagnostic snapshot of the last call, not authority to change renderer
    // state. samplesInWindow counts partial evidence; the completed mean is
    // present only on the call that finishes a window.
    struct Observation {
        Status status = Status::AwaitingSample;
        std::uint32_t samplesInWindow = 0;
        std::uint32_t cooldownRemaining = 0;
        std::uint32_t recoveryWindows = 0;
        std::optional<double> completedWindowMilliseconds;
        std::optional<float> recommendedScale;
    };

    [[nodiscard]] const Observation& lastObservation() const noexcept { return observation_; }

    [[nodiscard]] static constexpr const char* statusName(Status status) noexcept {
        switch (status) {
        case Status::AwaitingSample: return "awaiting sample";
        case Status::InvalidSubmissionBoundary: return "invalid submission boundary";
        case Status::InvalidContext: return "invalid context";
        case Status::ContextChanged: return "context changed";
        case Status::Suspended: return "suspended";
        case Status::DuplicateSample: return "duplicate sample";
        case Status::BeforeSubmissionCutoff: return "before submission cutoff";
        case Status::InvalidSample: return "invalid sample";
        case Status::Cooldown: return "cooldown";
        case Status::Collecting: return "collecting";
        case Status::Recovering: return "recovering";
        case Status::WithinBudget: return "within budget";
        case Status::AtScaleLimit: return "at scale limit";
        case Status::ScaleDown: return "scale down";
        case Status::ScaleUp: return "scale up";
        case Status::WorkloadChanged: return "workload changed";
        }
        return "unknown";
    }

    struct Config {
        double targetMilliseconds = 11.1;
        float minScale = 0.5f;
        float maxScale = 1.0f;
        float scaleStep = 0.05f;
        std::uint32_t samplesPerWindow = 8;
        std::uint32_t recoveryWindows = 3;
        std::uint32_t cooldownSamples = 16;
    };

    SceneRenderScaleAdvisor() : SceneRenderScaleAdvisor(Config{}) {}

    explicit SceneRenderScaleAdvisor(Config config) : config_(config) {
        if (!std::isfinite(config_.targetMilliseconds) || config_.targetMilliseconds <= 0.0 ||
            !validSceneRenderScale(config_.minScale) || !validSceneRenderScale(config_.maxScale) ||
            config_.minScale >= config_.maxScale || !std::isfinite(config_.scaleStep) ||
            config_.scaleStep <= 0.0f || config_.scaleStep > config_.maxScale - config_.minScale ||
            config_.samplesPerWindow == 0 || config_.recoveryWindows == 0) {
            throw std::invalid_argument("SceneRenderScaleAdvisor: invalid budget or scale policy");
        }
    }

    // One advisor belongs to one renderer/logical-device serial domain. Reset
    // explicitly before reusing it for another domain; generation changes alone
    // must NOT reset serial deduplication.
    void reset() noexcept {
        generation_ = 0;
        effectiveScale_ = 0.0f;
        lastSerial_ = 0;
        highestSubmittedSerial_ = 0;
        submissionBoundaryAvailable_ = false;
        contextInvalid_ = false;
        suspended_ = false;
        sampleCutoff_ = 0;
        cooldown_ = 0;
        workloadViewCount_ = 0;
        clearEvidence();
        observation_ = {};
    }

    // Call with current committed renderer state, even when the cached sample
    // has not changed. Suspend while a request is pending/blocked, or while the
    // host overrides quality. No allocation, waits or GPU calls occur here.
    //
    // Only complete, distinct samples from the current generation contribute.
    // Non-overlapping means above 105% of budget lower scale by one bounded
    // step. Recovery requires consecutive means below 85%. A recommendation
    // and any committed generation/scale change start a sample-based cooldown.
    // Current scales outside the configured interval suspend recommendations.
    // Supply the same renderer's latest accepted graphics-submission serial to
    // exclude work already in flight at each committed context change. Read it
    // with the current state outside recording, and observe every transition.
    // No fence wait is needed: a cutoff excludes older work regardless of when
    // it completes. Enabling this boundary, or resuming from suspension with
    // it present, starts a fresh evidence window beyond already accepted work.
    // Without it, delayed timings remain qualified only by target generation;
    // cooldown alone cannot identify a same-generation scale transition.
    // Eligible timings must also share active view count and per-view pixel
    // counts. A change discards that sample and restarts evidence/cooldown.
    // This qualifies completed telemetry; hosts still suspend advice during
    // workload transitions they control.
    [[nodiscard]] std::optional<float> observe(
        const RenderFrameGpuTelemetry& sample, std::uint64_t currentGeneration,
        float effectiveScale, bool suspended = false,
        std::optional<std::uint64_t> latestSubmittedSerial = std::nullopt) noexcept {
        std::optional<double> completedWindowMilliseconds;
        const auto finish = [this, &completedWindowMilliseconds](
                                Status status, std::optional<float> recommendation = std::nullopt) noexcept {
            observation_ = {status, sampleCount_, cooldown_, recoveryCount_,
                            completedWindowMilliseconds, recommendation};
            return recommendation;
        };
        // These values must share one monotonic graphics-queue serial domain.
        // Reject a future sample before it can poison serial deduplication.
        // Keep the highest known boundary even if a later call omits it.
        if (latestSubmittedSerial &&
            (*latestSubmittedSerial < highestSubmittedSerial_ ||
             sample.submissionSerial > *latestSubmittedSerial)) {
            clearEvidence();
            contextInvalid_ = true;
            return finish(Status::InvalidSubmissionBoundary);
        }
        const bool boundaryChanged = latestSubmittedSerial.has_value() !=
                                     submissionBoundaryAvailable_;
        submissionBoundaryAvailable_ = latestSubmittedSerial.has_value();
        if (latestSubmittedSerial) highestSubmittedSerial_ = *latestSubmittedSerial;
        const bool fresh = sample.submissionSerial != 0 &&
                           sample.submissionSerial > lastSerial_;
        if (fresh) lastSerial_ = sample.submissionSerial;
        const bool resumed = suspended_ && !suspended;
        suspended_ = suspended;

        if (currentGeneration == 0 || !std::isfinite(effectiveScale) ||
            effectiveScale < config_.minScale || effectiveScale > config_.maxScale) {
            clearEvidence();
            sampleCutoff_ = latestSubmittedSerial.value_or(0);
            contextInvalid_ = true;
            return finish(Status::InvalidContext);
        }
        if (generation_ != currentGeneration || effectiveScale_ != effectiveScale ||
            boundaryChanged || contextInvalid_ || (resumed && latestSubmittedSerial)) {
            const bool changed = generation_ != 0;
            cooldown_ = changed ? config_.cooldownSamples : 0;
            generation_ = currentGeneration;
            effectiveScale_ = effectiveScale;
            sampleCutoff_ = latestSubmittedSerial.value_or(0);
            contextInvalid_ = false;
            clearEvidence();
            workloadViewCount_ = 0;
            // The boundary may include the first submission with the new
            // state. Discarding it is conservative; later accepted work is
            // unambiguously beyond this observed transition.
            if (changed || latestSubmittedSerial) return finish(Status::ContextChanged);
        }
        if (suspended) {
            clearEvidence();
            return finish(Status::Suspended);
        }
        if (!sample.sampled || sample.submissionSerial == 0) {
            clearEvidence();
            return finish(Status::AwaitingSample);
        }
        if (!fresh) return finish(Status::DuplicateSample);
        if (sample.submissionSerial <= sampleCutoff_) return finish(Status::BeforeSubmissionCutoff);
        if (sample.truncated || sample.targetGeneration != currentGeneration ||
            sample.viewCount == 0 || sample.viewCount > PresentationResourceKey::kMaxViews ||
            !std::isfinite(sample.graphMilliseconds) || sample.graphMilliseconds <= 0.0) {
            clearEvidence();
            return finish(Status::InvalidSample);
        }
        for (std::uint32_t view = 0; view < sample.viewCount; ++view) {
            if (sample.viewPixelCounts[view] == 0) {
                clearEvidence();
                return finish(Status::InvalidSample);
            }
        }
        // Only eligible, distinct samples define the workload domain; inactive
        // view slots do not participate in its identity.
        bool workloadChanged = workloadViewCount_ != 0 && workloadViewCount_ != sample.viewCount;
        if (workloadViewCount_ == sample.viewCount) {
            for (std::uint32_t view = 0; view < sample.viewCount; ++view) {
                workloadChanged = workloadChanged || workloadPixelCounts_[view] != sample.viewPixelCounts[view];
            }
        }
        if (workloadViewCount_ == 0 || workloadChanged) {
            workloadViewCount_ = sample.viewCount;
            for (std::uint32_t view = 0; view < sample.viewCount; ++view) {
                workloadPixelCounts_[view] = sample.viewPixelCounts[view];
            }
            if (workloadChanged) {
                clearEvidence();
                cooldown_ = config_.cooldownSamples;
                return finish(Status::WorkloadChanged);
            }
        }
        if (cooldown_ != 0) {
            --cooldown_;
            return finish(Status::Cooldown);
        }

        // Online mean avoids overflow even for very large finite timings.
        ++sampleCount_;
        meanMilliseconds_ += (sample.graphMilliseconds - meanMilliseconds_) / sampleCount_;
        if (sampleCount_ < config_.samplesPerWindow) return finish(Status::Collecting);
        completedWindowMilliseconds = meanMilliseconds_;
        const double ratio = meanMilliseconds_ / config_.targetMilliseconds;
        sampleCount_ = 0;
        meanMilliseconds_ = 0.0;

        float next = effectiveScale;
        if (ratio > 1.05) {
            recoveryCount_ = 0;
            next = std::max(config_.minScale, effectiveScale - config_.scaleStep);
        } else if (ratio < 0.85) {
            if (++recoveryCount_ < config_.recoveryWindows) return finish(Status::Recovering);
            recoveryCount_ = 0;
            next = std::min(config_.maxScale, effectiveScale + config_.scaleStep);
        } else {
            recoveryCount_ = 0;
            return finish(Status::WithinBudget);
        }
        if (next == effectiveScale) return finish(Status::AtScaleLimit);
        cooldown_ = config_.cooldownSamples;
        return finish(next < effectiveScale ? Status::ScaleDown : Status::ScaleUp, next);
    }

private:
    void clearEvidence() noexcept {
        sampleCount_ = 0;
        recoveryCount_ = 0;
        meanMilliseconds_ = 0.0;
    }

    Config config_;
    std::uint64_t generation_ = 0;
    std::uint64_t lastSerial_ = 0;
    std::uint64_t highestSubmittedSerial_ = 0;
    bool submissionBoundaryAvailable_ = false;
    bool contextInvalid_ = false;
    bool suspended_ = false;
    std::uint64_t sampleCutoff_ = 0;
    float effectiveScale_ = 0.0f;
    std::uint32_t cooldown_ = 0;
    std::uint32_t sampleCount_ = 0;
    std::uint32_t recoveryCount_ = 0;
    std::uint32_t workloadViewCount_ = 0;
    std::array<std::uint64_t, PresentationResourceKey::kMaxViews> workloadPixelCounts_{};
    double meanMilliseconds_ = 0.0;
    Observation observation_;
};

} // namespace mgfx
