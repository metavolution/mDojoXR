#pragma once

// Optional dependency-inclusive graph timings, joined to the existing measured
// retired cohort. This observer neither changes scheduling nor waits for GPU work.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <span>
#include <string_view>
#include <vector>

#include "mgfx/RenderTelemetry.h"
#include "mgfx/vk/FrameGpuTiming.h"

namespace mdojo {

// Synchronous borrow only. The live owner qualifies native serials by device
// and renderer; its last-good telemetry can belong to an older submission.
struct GfxGraphPassSource {
    const mgfx::RenderFrameGpuTelemetry* telemetry = nullptr;
    std::uint64_t device = 0;
    std::uint64_t renderer = 0;
};

class GfxGraphPassProfile {
public:
    static constexpr std::size_t kMaxPasses = 96;
    static constexpr std::size_t kMaxNameBytes = 127;
    enum class Unknown : std::size_t { Missing, Identity, Truncated, Invalid, Capacity, Allocation, Count };
    struct Pass {
        std::array<char, kMaxNameBytes + 1> nameBytes{};
        std::uint32_t nameLength = 0;
        std::uint32_t samples = 0;
        double totalMs = 0;
        double maxMs = 0;
        std::uint64_t imageBarriers = 0;
        std::uint64_t bufferBarriers = 0;
        [[nodiscard]] std::string_view name() const noexcept { return {nameBytes.data(), nameLength}; }
    };

    void enable(std::uint32_t alreadyMeasured) noexcept {
        if (m_enabled) return;
        m_enabled = true;
        m_unknown[static_cast<std::size_t>(Unknown::Missing)] = alreadyMeasured;
        // One bounded cold diagnostic allocation. Stable vocabulary updates do
        // not allocate in the per-frame observer. Failure cannot fail rendering.
        try { m_passes.reserve(kMaxPasses); }
        catch (...) { m_allocationFailed = true; }
    }

    void observe(const mgfx::vk::GpuTimingSample& sample, std::uint64_t device,
                 const GfxGraphPassSource* source) noexcept {
        if (!m_enabled) return;
        const auto reject = [this](Unknown reason) { ++m_unknown[static_cast<std::size_t>(reason)]; };
        if (m_allocationFailed) { reject(Unknown::Allocation); return; }
        if (!source || !source->telemetry) { reject(Unknown::Missing); return; }
        const auto& graph = *source->telemetry;
        const auto& id = sample.identity;
        // Logical timing sequence and native graphics serial are different IDs.
        if (!sample.retired || id.nativeSubmissionSerial == 0 || !graph.sampled ||
            graph.submissionSerial != id.nativeSubmissionSerial ||
            source->device != device || source->renderer == 0 || source->renderer != id.workload.renderer ||
            graph.submissionSerial <= m_lastNative || graph.targetGeneration == 0 ||
            (m_target != 0 && graph.targetGeneration != m_target) ||
            graph.viewCount != id.workload.views || graph.viewCount == 0 || graph.viewCount > 2) {
            reject(Unknown::Identity); return;
        }
        const std::uint64_t pixels = std::uint64_t(id.workload.sceneWidth) * id.workload.sceneHeight;
        if (pixels == 0) { reject(Unknown::Identity); return; }
        for (std::uint32_t view = 0; view < graph.viewCount; ++view)
            if (graph.viewPixelCounts[view] != pixels) { reject(Unknown::Identity); return; }
        if (graph.truncated) { reject(Unknown::Truncated); return; }
        if (graph.passes.empty() || graph.passes.size() > kMaxPasses) { reject(Unknown::Capacity); return; }
        const double frameMs = sample.seconds * 1000.0;
        if (!sample.available || !std::isfinite(frameMs) || frameMs < 0 ||
            !std::isfinite(graph.graphMilliseconds) || graph.graphMilliseconds < 0 ||
            graph.graphMilliseconds > frameMs + 0.000001 ||
            !std::isfinite(m_graphTotalMs + graph.graphMilliseconds)) { reject(Unknown::Invalid); return; }
        std::size_t newNames = 0;
        for (std::size_t i = 0; i < graph.passes.size(); ++i) {
            const auto& pass = graph.passes[i];
            if (pass.name.empty() || pass.name.size() > kMaxNameBytes ||
                !std::all_of(pass.name.begin(), pass.name.end(), [](unsigned char c) { return c >= 32 && c <= 126; }) ||
                !std::isfinite(pass.milliseconds) || pass.milliseconds < 0 ||
                pass.milliseconds > graph.graphMilliseconds + 0.000001) {
                reject(Unknown::Invalid); return;
            }
            for (std::size_t j = 0; j < i; ++j)
                if (graph.passes[j].name == pass.name) { reject(Unknown::Invalid); return; }
            const auto existing = find(pass.name);
            if (existing == m_passes.end()) ++newNames;
            else if (!std::isfinite(existing->totalMs + pass.milliseconds)) {
                reject(Unknown::Invalid); return;
            }
        }
        if (newNames > kMaxPasses - m_passes.size()) { reject(Unknown::Capacity); return; }
        // All validation precedes mutation: an incomplete sample contributes no
        // partial pass observations, and absent conditional passes are not zeros.
        for (const auto& pass : graph.passes) {
            auto found = find(pass.name);
            if (found == m_passes.end()) {
                Pass stats{};
                stats.nameLength = static_cast<std::uint32_t>(pass.name.size());
                std::copy(pass.name.begin(), pass.name.end(), stats.nameBytes.begin());
                m_passes.push_back(stats); // Capacity was reserved once at enable.
                found = std::prev(m_passes.end());
            }
            ++found->samples;
            found->totalMs += pass.milliseconds;
            found->maxMs = std::max(found->maxMs, pass.milliseconds);
            found->imageBarriers += pass.imageBarrierCount;
            found->bufferBarriers += pass.bufferBarrierCount;
        }
        if (m_known == 0) { m_firstNative = graph.submissionSerial; m_target = graph.targetGeneration; }
        m_lastNative = graph.submissionSerial;
        m_graphTotalMs += graph.graphMilliseconds;
        ++m_known;
    }

    [[nodiscard]] bool enabled() const noexcept { return m_enabled; }
    [[nodiscard]] std::uint32_t knownSamples() const noexcept { return m_known; }
    [[nodiscard]] const auto& unknownReasons() const noexcept { return m_unknown; }
    [[nodiscard]] std::uint32_t unknownSamples() const noexcept {
        std::uint32_t count = 0; for (auto value : m_unknown) count += value; return count;
    }
    [[nodiscard]] std::uint64_t targetGeneration() const noexcept { return m_target; }
    [[nodiscard]] std::uint64_t firstNativeSerial() const noexcept { return m_firstNative; }
    [[nodiscard]] std::uint64_t lastNativeSerial() const noexcept { return m_lastNative; }
    [[nodiscard]] double averageGraphMs() const noexcept { return m_known ? m_graphTotalMs / m_known : 0; }
    [[nodiscard]] std::span<const Pass> passes() const noexcept { return m_passes; }

private:
    [[nodiscard]] std::vector<Pass>::iterator find(std::string_view name) noexcept {
        return std::find_if(m_passes.begin(), m_passes.end(),
            [name](const Pass& pass) { return pass.name() == name; });
    }
    bool m_enabled = false;
    bool m_allocationFailed = false;
    std::uint32_t m_known = 0;
    std::array<std::uint32_t, static_cast<std::size_t>(Unknown::Count)> m_unknown{};
    std::uint64_t m_target = 0, m_firstNative = 0, m_lastNative = 0;
    double m_graphTotalMs = 0;
    std::vector<Pass> m_passes;
};
} // namespace mdojo
