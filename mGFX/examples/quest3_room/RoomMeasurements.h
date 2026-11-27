#pragma once

#include "mgfx/FrameDrawIndex.h"
#include "mgfx/RenderTelemetry.h"
#include "mgfx/vk/FrameTiming.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <vector>

namespace quest3_room {

// Sample-local evidence: observe only calls whose start is in the measured window.
// Construction and write are cold operations; observe does not allocate or do IO.
class RoomMeasurements {
public:
    static constexpr std::size_t capacity = 16384;

    RoomMeasurements();
    void observe(double callSeconds, const mgfx::vk::FrameTimingSample& timing,
                 const mgfx::RenderFrameSubmissionObservation& submission,
                 const mgfx::FrameDrawIndex::CullingAdmission& culling) noexcept;
    void write(std::ostream& out) const;
    [[nodiscard]] bool hasSubmissions() const noexcept { return m_submitted != 0; }
    [[nodiscard]] bool capacityExceeded() const noexcept { return m_capacityExceeded; }

private:
    struct AdmissionRange {
        std::uint64_t sum = 0, min = 0, max = 0;
        void add(std::uint64_t value, bool first, bool& saturated) noexcept;
    };
    std::vector<double> m_cpuCalls;
    std::vector<double> m_cpuSubmitted;
    std::vector<double> m_gpuSeconds;
    std::uint64_t m_calls = 0, m_attempted = 0, m_submitted = 0;
    std::uint64_t m_interrupted = 0, m_unknownOutcome = 0, m_otherOutcome = 0;
    std::uint64_t m_invalidCpu = 0, m_sampled = 0;
    std::array<std::uint64_t, 12> m_outcomes{};
    std::array<std::uint64_t, 5> m_gpuStatuses{};
    std::uint64_t m_unknownGpuStatus = 0;
    std::uint64_t m_gpuAccepted = 0, m_firstGpuAccepted = 0, m_lastGpuAccepted = 0;
    std::uint64_t m_gpuAcceptanceAnomalies = 0;
    std::uint64_t m_gpuRetired = 0, m_lastGpuRetired = 0;
    std::uint64_t m_gpuAvailable = 0, m_gpuInvalid = 0, m_gpuUnavailable = 0;
    std::uint64_t m_gpuOutOfWindow = 0, m_gpuDuplicateOrOutOfOrder = 0;
    std::uint64_t m_gpuIdentityChanges = 0;
    bool m_gpuIdentityKnown = false;
    mgfx::vk::GpuTimingIdentity m_firstGpuIdentity{};
    std::uint64_t m_renderObserved = 0, m_renderMissingOrStale = 0;
    std::uint64_t m_renderIdentityChanges = 0, m_lastRenderSerial = 0;
    bool m_renderIdentityKnown = false;
    mgfx::RenderFrameSubmissionObservation m_firstRenderIdentity{};
    std::uint64_t m_admissionObserved = 0;
    AdmissionRange m_candidateDraws, m_candidateIndices, m_admittedIndirectDraws;
    AdmissionRange m_directFallbackDraws, m_policyBypassDraws, m_cullingCapacity;
    std::uint64_t m_retiredSelectionKnown = 0, m_retiredSelectionMissing = 0;
    std::uint64_t m_retiredSelectionGenericCulling = 0;
    bool m_visibilitySaturated = false;
    bool m_capacityExceeded = false;
};

} // namespace quest3_room
