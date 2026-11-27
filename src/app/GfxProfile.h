#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "app/FrameStats.h"
#include "app/GfxGraphPassProfile.h"

namespace mdojo {

enum class GfxProfileMode : std::uint8_t { Off, Room01 };

[[nodiscard]] inline bool parseGfxProfileMode(
    std::string_view token, GfxProfileMode& out) noexcept {
    if (token == "room01") { out = GfxProfileMode::Room01; return true; }
    if (token == "off") { out = GfxProfileMode::Off; return true; }
    return false;
}

enum class GfxProfileStatus : std::uint8_t {
    Disabled, Waiting, Warming, Measuring, Complete, Unavailable, Invalidated, Incomplete,
};

[[nodiscard]] inline constexpr const char* gfxProfileStatusName(GfxProfileStatus value) noexcept {
    switch (value) {
        case GfxProfileStatus::Disabled: return "disabled";
        case GfxProfileStatus::Waiting: return "waiting";
        case GfxProfileStatus::Warming: return "warming";
        case GfxProfileStatus::Measuring: return "measuring";
        case GfxProfileStatus::Complete: return "complete";
        case GfxProfileStatus::Unavailable: return "unavailable";
        case GfxProfileStatus::Invalidated: return "invalidated";
        case GfxProfileStatus::Incomplete: return "incomplete";
    }
    return "unknown";
}

// A receipt-driven GPU window, not a second run loop. Counts refer to retired
// accepted submissions; neither wall time nor the current gameplay step can
// relabel delayed observations. The default observer is fixed and clock-free;
// optional graph attribution reserves one bounded vocabulary at first use.
class GfxProfileWindow {
public:
    static constexpr std::uint32_t kWarmup = 180;
    static constexpr std::uint32_t kMeasurement = 900;

    // Fixed measurement cohort only. Missing/invalid observations stay unknown,
    // independently of whether that retired submission has usable timestamps.
    struct PassSelectionCounts {
        std::uint32_t knownSamples = 0;
        std::uint32_t shadowCasterSamples = 0;
        std::uint32_t shadowRasterSamples = 0;
        std::uint32_t shadowLayoutOnlySamples = 0;
        std::uint32_t translucentSamples = 0;
        std::uint32_t genericCullingSamples = 0;
    };

    // Existence per eye, not a draw count or evidence of rasterized pixels.
    struct GuideRecordingCounts {
        std::uint32_t knownSamples = 0;
        std::array<std::uint32_t, 2> recordedViewSamples{};
        std::uint32_t allViewsSamples = 0;
    };

    void configure(GfxProfileMode mode) noexcept {
        *this = GfxProfileWindow{};
        if (mode != GfxProfileMode::Off) {
            m_status = GfxProfileStatus::Waiting;
            m_reason = "waiting-for-rendered-views";
        }
    }

    void observe(const mgfx::vk::FrameTimingSample& timing, std::uint64_t device,
                 const GfxGraphPassSource* graphSource = nullptr) noexcept {
        if (!active() || !timing.attempted) return;
        if (graphSource) m_graphPasses.enable(m_measured);
        m_facility = timing.gpuTimingStatus;
        if (m_facility != mgfx::vk::GpuTimingStatus::Ready) {
            m_status = GfxProfileStatus::Unavailable;
            m_reason = "timestamp-facility-unavailable";
            return;
        }
        const auto& sample = timing.retiredGpu;
        if (sample.retired && sample.identity.submission != 0) {
            const auto& id = sample.identity;
            if (m_lastSubmission == 0 && !sample.renderCoverage.complete(id.workload.views))
                return; // Empty/unknown startup submissions cannot start a GPU window.
            if (m_lastSubmission == 0) {
                m_device = device;
                m_identity = id;
                m_status = GfxProfileStatus::Warming;
            } else if (device != m_device || id.workload != m_identity.workload ||
                       id.presentation != m_identity.presentation ||
                       id.width != m_identity.width || id.height != m_identity.height) {
                invalidate("workload-changed");
                return;
            } else if (id.submission <= m_lastSubmission) {
                return; // Duplicate/older copied receipt, never another sample.
            } else if (id.submission - m_lastSubmission != 1) {
                invalidate("submission-gap");
                return;
            }
            if (!sample.renderCoverage.complete(id.workload.views)) {
                invalidate("incomplete-render-views");
                return;
            }
            m_lastSubmission = id.submission;
            if (m_warmed < kWarmup) {
                ++m_warmed;
            } else {
                if (m_measured == 0) m_firstMeasuredSubmission = id.submission;
                ++m_measured;
                m_graphPasses.observe(sample, device, graphSource);
                const auto& selection = sample.passSelection;
                if (selection.valid()) {
                    ++m_passSelections.knownSamples;
                    if (selection.hasShadowCasters) ++m_passSelections.shadowCasterSamples;
                    if (selection.shadowRasterEnabled) ++m_passSelections.shadowRasterSamples;
                    if (selection.shadowImagesOwned && !selection.shadowRasterEnabled)
                        ++m_passSelections.shadowLayoutOnlySamples;
                    if (selection.translucentEnabled) ++m_passSelections.translucentSamples;
                    if (selection.hasGenericCullingDraws) ++m_passSelections.genericCullingSamples;
                }
                const auto& guide = sample.guideDrawRecording;
                if (guide.valid() && guide.viewCount == id.workload.views) {
                    ++m_guideRecordings.knownSamples;
                    for (std::uint32_t view = 0; view < guide.viewCount; ++view) {
                        if ((guide.recordedViewMask & (1u << view)) != 0)
                            ++m_guideRecordings.recordedViewSamples[view];
                    }
                    if (guide.recordedViewMask == (1u << guide.viewCount) - 1u)
                        ++m_guideRecordings.allViewsSamples;
                }
                if (sample.available && std::isfinite(sample.seconds) && sample.seconds >= 0 &&
                    std::isfinite(sample.seconds * 1000.0)) {
                    m_durations.addFrame(sample.seconds);
                    if ((!id.workload.renderRecipe.known || id.workload.renderRecipe.bloomEnabled) &&
                        sample.bloom.complete(id.workload.views)) {
                        double total = 0;
                        for (std::uint32_t v = 0; v < id.workload.views; ++v)
                            total += sample.bloom.seconds[v];
                        if (std::isfinite(total) && total >= 0 && total <= sample.seconds) {
                            ++m_bloomSamples;
                            m_bloomTotalSeconds += total;
                        }
                    }
                    if (sample.stages.available) {
                        const std::array<double, mgfx::vk::kGpuStageMarkerCount> stageSecs{
                            sample.stages.shadowAndGlobalSeconds,
                            sample.stages.sceneAndViewPostSeconds,
                            sample.stages.exposureSeconds,
                            sample.stages.compositionAndHudSeconds,
                        };
                        bool finiteStages = true;
                        for (double s : stageSecs) {
                            if (!std::isfinite(s) || s < 0.0 || !std::isfinite(s * 1000.0)) {
                                finiteStages = false;
                                break;
                            }
                        }
                        double stageTotal = 0;
                        for (double s : stageSecs) stageTotal += s;
                        finiteStages = finiteStages && stageTotal <= sample.seconds + 1e-12 &&
                            (!id.workload.renderRecipe.direct() || sample.stages.exposureSeconds == 0);
                        if (finiteStages) {
                            ++m_stageSamples;
                            for (std::size_t i = 0; i < mgfx::vk::kGpuStageMarkerCount; ++i) {
                                m_stageTotalSeconds[i] += stageSecs[i];
                            }
                        }
                    }
                } else {
                    ++m_unavailable;
                }
                m_status = m_measured == kMeasurement
                    ? GfxProfileStatus::Complete : GfxProfileStatus::Measuring;
                if (m_status == GfxProfileStatus::Complete) m_reason = "window-complete";
            }
        }
        if (timing.interrupted || (timing.outcomeKnown &&
                mgfx::vk::frameOutcomeRequiresHostRecovery(timing.outcome))) {
            invalidate("presentation-interrupted");
        } else if (!timing.submitted) {
            interrupt();
        }
    }

    // Suspended/no-receipt host iterations have no invented GPU duration.
    void interrupt() noexcept {
        if (m_lastSubmission != 0) invalidate("presentation-suspended");
    }
    void workloadChanged() noexcept { invalidate("workload-changed"); }
    void finish() noexcept {
        if (!active()) return;
        m_status = GfxProfileStatus::Incomplete;
        m_reason = "run-ended-before-window";
    }
    [[nodiscard]] bool active() const noexcept {
        return m_status == GfxProfileStatus::Waiting || m_status == GfxProfileStatus::Warming ||
               m_status == GfxProfileStatus::Measuring;
    }
    [[nodiscard]] bool enabled() const noexcept { return m_status != GfxProfileStatus::Disabled; }
    [[nodiscard]] bool terminal() const noexcept { return enabled() && !active(); }
    [[nodiscard]] bool completeWithAvailableSamples() const noexcept {
        return m_status == GfxProfileStatus::Complete && m_measured == kMeasurement &&
               m_unavailable == 0 && m_durations.frames() == kMeasurement;
    }
    [[nodiscard]] GfxProfileStatus status() const noexcept { return m_status; }
    [[nodiscard]] const char* reason() const noexcept { return m_reason; }
    [[nodiscard]] mgfx::vk::GpuTimingStatus facility() const noexcept { return m_facility; }
    [[nodiscard]] std::uint64_t device() const noexcept { return m_device; }
    [[nodiscard]] const mgfx::vk::GpuTimingIdentity& identity() const noexcept { return m_identity; }
    [[nodiscard]] std::uint64_t lastSubmission() const noexcept { return m_lastSubmission; }
    [[nodiscard]] std::uint64_t firstMeasuredSubmission() const noexcept { return m_firstMeasuredSubmission; }
    [[nodiscard]] std::uint32_t warmed() const noexcept { return m_warmed; }
    [[nodiscard]] std::uint32_t measured() const noexcept { return m_measured; }
    [[nodiscard]] std::uint32_t unavailable() const noexcept { return m_unavailable; }
    [[nodiscard]] const PassSelectionCounts& passSelections() const noexcept {
        return m_passSelections;
    }
    [[nodiscard]] const GuideRecordingCounts& guideRecordings() const noexcept {
        return m_guideRecordings;
    }
    [[nodiscard]] const GfxGraphPassProfile& graphPasses() const noexcept { return m_graphPasses; }
    [[nodiscard]] const FrameStats& durations() const noexcept { return m_durations; }
    [[nodiscard]] std::uint32_t bloomSamples() const noexcept { return m_bloomSamples; }
    [[nodiscard]] double averageBloomMs() const noexcept {
        return m_bloomSamples ? 1000.0 * m_bloomTotalSeconds / m_bloomSamples : 0.0;
    }
    [[nodiscard]] std::uint32_t stageSamples() const noexcept { return m_stageSamples; }
    [[nodiscard]] double averageStageMs(mgfx::vk::GpuStageMarker stage) const noexcept {
        if (m_stageSamples == 0) return 0.0;
        const auto idx = static_cast<std::size_t>(stage);
        if (idx >= mgfx::vk::kGpuStageMarkerCount) return 0.0;
        return (m_stageTotalSeconds[idx] * 1000.0) / static_cast<double>(m_stageSamples);
    }

private:
    void invalidate(const char* reason) noexcept {
        if (!active()) return;
        m_status = GfxProfileStatus::Invalidated;
        m_reason = reason;
    }
    GfxProfileStatus m_status = GfxProfileStatus::Disabled;
    mgfx::vk::GpuTimingStatus m_facility = mgfx::vk::GpuTimingStatus::Disabled;
    const char* m_reason = "not-requested";
    std::uint64_t m_device = 0;
    mgfx::vk::GpuTimingIdentity m_identity{};
    std::uint64_t m_lastSubmission = 0;
    std::uint64_t m_firstMeasuredSubmission = 0;
    std::uint32_t m_warmed = 0;
    std::uint32_t m_measured = 0;
    std::uint32_t m_unavailable = 0;
    PassSelectionCounts m_passSelections{};
    GuideRecordingCounts m_guideRecordings{};
    GfxGraphPassProfile m_graphPasses{};
    FrameStats m_durations{};
    std::uint32_t m_bloomSamples = 0;
    double m_bloomTotalSeconds = 0;
    std::uint32_t m_stageSamples = 0;
    std::array<double, mgfx::vk::kGpuStageMarkerCount> m_stageTotalSeconds{};
};

} // namespace mdojo
