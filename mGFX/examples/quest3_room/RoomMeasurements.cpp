#include "RoomMeasurements.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <ostream>
#include <vector>

namespace quest3_room {
namespace {

bool validSeconds(double seconds) noexcept {
    return std::isfinite(seconds) && seconds >= 0.0;
}

void saturatedAdd(std::uint64_t& total, std::uint64_t value, bool& saturated) noexcept {
    if (value > std::numeric_limits<std::uint64_t>::max() - total) {
        total = std::numeric_limits<std::uint64_t>::max();
        saturated = true;
    } else {
        total += value;
    }
}

bool sameGpuWorkload(const mgfx::vk::GpuTimingIdentity& a,
                     const mgfx::vk::GpuTimingIdentity& b) noexcept {
    return a.workload == b.workload && a.presentation == b.presentation &&
           a.width == b.width && a.height == b.height;
}

bool sameExtent(const mgfx::RenderFrameSubmissionObservation::Extent& a,
                const mgfx::RenderFrameSubmissionObservation::Extent& b) noexcept {
    return a.width == b.width && a.height == b.height;
}

bool sameShader(const mgfx::ShaderModuleContentIdentity& a,
                const mgfx::ShaderModuleContentIdentity& b) noexcept {
    return a.byteCount == b.byteCount && a.sha256 == b.sha256;
}

bool sameShaders(const mgfx::GraphicsShaderContentIdentity& a,
                 const mgfx::GraphicsShaderContentIdentity& b) noexcept {
    return sameShader(a.vertex, b.vertex) && sameShader(a.fragment, b.fragment);
}

bool sameSpecialization(const mgfx::RenderPostFragmentSpecializationObservation& a,
                        const mgfx::RenderPostFragmentSpecializationObservation& b) noexcept {
    return a.enabledEffects0To63 == b.enabledEffects0To63 &&
           a.enabledEffects64To67 == b.enabledEffects64To67 &&
           a.softwareSrgbEncode == b.softwareSrgbEncode &&
           a.postStage == b.postStage && a.known == b.known;
}

bool sameEncoding(const mgfx::RenderOutputEncodingObservation& a,
                  const mgfx::RenderOutputEncodingObservation& b) noexcept {
    return a.targetGeneration == b.targetGeneration && a.nativeColorFormat == b.nativeColorFormat &&
           a.shaderSrgbEncode == b.shaderSrgbEncode &&
           a.attachmentSrgbEncodeKnown == b.attachmentSrgbEncodeKnown &&
           a.attachmentSrgbEncode == b.attachmentSrgbEncode &&
           a.composedImageAa == b.composedImageAa &&
           sameShaders(a.finalPostShaders, b.finalPostShaders) &&
           sameShaders(a.compositionShaders, b.compositionShaders) &&
           sameSpecialization(a.finalSpecialization, b.finalSpecialization) &&
           sameSpecialization(a.compositionSpecialization, b.compositionSpecialization);
}

bool sameRenderIdentity(const mgfx::RenderFrameSubmissionObservation& a,
                        const mgfx::RenderFrameSubmissionObservation& b) noexcept {
    if (a.swapchainGeneration != b.swapchainGeneration ||
        a.targetGeneration != b.targetGeneration || a.desktop != b.desktop ||
        a.usesRetainedGeneration != b.usesRetainedGeneration ||
        a.viewCount != b.viewCount || !sameExtent(a.surfaceExtent, b.surfaceExtent)) return false;
    for (std::size_t i = 0; i < a.outputExtents.size(); ++i) {
        if (!sameExtent(a.outputExtents[i], b.outputExtents[i]) ||
            !sameExtent(a.sceneExtents[i], b.sceneExtents[i]) ||
            a.sceneSamples[i] != b.sceneSamples[i] ||
            a.translucentSamples[i] != b.translucentSamples[i] ||
            !sameEncoding(a.outputEncodings[i], b.outputEncodings[i])) return false;
    }
    return true;
}

void distribution(std::ostream& out, const char* label, const std::vector<double>& values) {
    out << label << ": count=" << values.size();
    if (values.empty()) {
        out << " missing\n";
        return;
    }
    auto sorted = values; // The only sorting and copying occurs after measurement.
    std::sort(sorted.begin(), sorted.end());
    double sum = 0.0;
    for (double value : sorted) sum += value;
    const auto percentile = [&sorted](double p) {
        const auto rank = static_cast<std::size_t>(std::ceil(p * sorted.size()));
        return sorted[rank - 1] * 1000.0;
    };
    out << std::fixed << std::setprecision(3)
        << " mean_ms=" << sum / sorted.size() * 1000.0
        << " min_ms=" << sorted.front() * 1000.0
        << " p50_ms=" << percentile(0.50) << " p95_ms=" << percentile(0.95)
        << " p99_ms=" << percentile(0.99) << " max_ms=" << sorted.back() * 1000.0
        << " (nearest rank)\n";
}

constexpr std::array<const char*, 12> outcomeNames = {
    "skipped-zero-extent", "skipped-swapchain-recreated",
    "skipped-render-target-rebuild-failed", "skipped-image-unavailable",
    "submitted-presented", "submitted-swapchain-recreated",
    "submitted-swapchain-recreation-deferred", "surface-replacement-required",
    "device-reconstruction-required", "skipped-presentation-unavailable",
    "submitted-presentation-skipped", "skipped-render-target-retirement-pending"};

} // namespace

RoomMeasurements::RoomMeasurements() {
    m_cpuCalls.reserve(capacity);
    m_cpuSubmitted.reserve(capacity);
    m_gpuSeconds.reserve(capacity);
}

void RoomMeasurements::AdmissionRange::add(std::uint64_t value, bool first,
                                            bool& saturated) noexcept {
    saturatedAdd(sum, value, saturated);
    if (first) min = max = value;
    else {
        min = std::min(min, value);
        max = std::max(max, value);
    }
}

void RoomMeasurements::observe(double callSeconds, const mgfx::vk::FrameTimingSample& timing,
                               const mgfx::RenderFrameSubmissionObservation& submission,
                               const mgfx::FrameDrawIndex::CullingAdmission& culling) noexcept {
    ++m_calls;
    if (timing.attempted) ++m_attempted;
    if (timing.sampled) ++m_sampled;
    if (timing.interrupted) ++m_interrupted;
    if (!timing.outcomeKnown) {
        ++m_unknownOutcome;
    } else {
        const auto index = static_cast<std::size_t>(timing.outcome);
        if (index < m_outcomes.size()) ++m_outcomes[index];
        else ++m_otherOutcome;
    }
    if (validSeconds(callSeconds)) {
        if (m_cpuCalls.size() < capacity) m_cpuCalls.push_back(callSeconds);
        else m_capacityExceeded = true;
    } else {
        ++m_invalidCpu;
    }
    if (timing.submitted) {
        ++m_submitted;
        if (validSeconds(callSeconds)) {
            if (m_cpuSubmitted.size() < capacity) m_cpuSubmitted.push_back(callSeconds);
            else m_capacityExceeded = true;
        }
        if (submission.submissionSerial == 0 || submission.submissionSerial <= m_lastRenderSerial) {
            ++m_renderMissingOrStale;
        } else {
            m_lastRenderSerial = submission.submissionSerial;
            ++m_renderObserved;
            const bool firstAdmission = m_admissionObserved == 0;
            saturatedAdd(m_admissionObserved, 1, m_visibilitySaturated);
            m_candidateDraws.add(culling.candidateDraws, firstAdmission, m_visibilitySaturated);
            m_candidateIndices.add(culling.candidateIndices, firstAdmission, m_visibilitySaturated);
            m_admittedIndirectDraws.add(culling.admittedIndirectDraws, firstAdmission, m_visibilitySaturated);
            m_directFallbackDraws.add(culling.directFallbackDraws, firstAdmission, m_visibilitySaturated);
            m_policyBypassDraws.add(culling.policyBypassDraws, firstAdmission, m_visibilitySaturated);
            if (firstAdmission) m_cullingCapacity.min = m_cullingCapacity.max = culling.capacity;
            else {
                m_cullingCapacity.min = std::min(m_cullingCapacity.min, std::uint64_t{culling.capacity});
                m_cullingCapacity.max = std::max(m_cullingCapacity.max, std::uint64_t{culling.capacity});
            }
            if (!m_renderIdentityKnown) {
                m_firstRenderIdentity = submission;
                m_renderIdentityKnown = true;
            } else if (!sameRenderIdentity(m_firstRenderIdentity, submission)) {
                ++m_renderIdentityChanges;
            }
        }
    }

    const auto status = static_cast<std::size_t>(timing.gpuTimingStatus);
    if (status < m_gpuStatuses.size()) ++m_gpuStatuses[status];
    else ++m_unknownGpuStatus;
    const auto accepted = timing.acceptedGpuSubmission;
    if (accepted != 0) {
        if (m_gpuAccepted == 0) m_firstGpuAccepted = accepted;
        else if (accepted <= m_lastGpuAccepted) ++m_gpuAcceptanceAnomalies;
        m_lastGpuAccepted = accepted;
        ++m_gpuAccepted;
    }
    const auto& gpu = timing.retiredGpu;
    if (!gpu.retired) return;
    const auto id = gpu.identity.submission;
    if (m_gpuAccepted == 0 || id == 0 || id < m_firstGpuAccepted || id > m_lastGpuAccepted) {
        ++m_gpuOutOfWindow;
        return;
    }
    if (id <= m_lastGpuRetired) {
        ++m_gpuDuplicateOrOutOfOrder;
        return;
    }
    m_lastGpuRetired = id;
    ++m_gpuRetired;
    if (gpu.passSelection.valid()) {
        saturatedAdd(m_retiredSelectionKnown, 1, m_visibilitySaturated);
        if (gpu.passSelection.hasGenericCullingDraws)
            saturatedAdd(m_retiredSelectionGenericCulling, 1, m_visibilitySaturated);
    } else {
        saturatedAdd(m_retiredSelectionMissing, 1, m_visibilitySaturated);
    }
    if (!m_gpuIdentityKnown) {
        m_firstGpuIdentity = gpu.identity;
        m_gpuIdentityKnown = true;
    }
    const bool compatible = sameGpuWorkload(m_firstGpuIdentity, gpu.identity);
    if (!compatible) ++m_gpuIdentityChanges;
    if (!gpu.available) {
        ++m_gpuUnavailable;
    } else if (!validSeconds(gpu.seconds)) {
        ++m_gpuInvalid;
    } else {
        ++m_gpuAvailable;
        if (compatible) {
            if (m_gpuSeconds.size() < capacity) m_gpuSeconds.push_back(gpu.seconds);
            else m_capacityExceeded = true;
        }
    }
}

void RoomMeasurements::write(std::ostream& out) const {
    out << "Measured calls=" << m_calls << " attempted=" << m_attempted
        << " submitted=" << m_submitted << " interrupted=" << m_interrupted
        << " unknown-outcome=" << m_unknownOutcome << " other-outcome=" << m_otherOutcome
        << " diagnostic-cpu-sampled=" << m_sampled << " invalid-cpu-duration=" << m_invalidCpu << '\n';
    out << "Outcomes:";
    for (std::size_t i = 0; i < m_outcomes.size(); ++i)
        out << ' ' << outcomeNames[i] << '=' << m_outcomes[i];
    out << '\n';
    out << "CPU runFrame call duration includes waits; excludes host polling and sleep.\n";
    distribution(out, "CPU all calls", m_cpuCalls);
    distribution(out, "CPU submitted calls", m_cpuSubmitted);
    out << "Render submission observations=" << m_renderObserved
        << " missing-or-stale=" << m_renderMissingOrStale
        << " differing-from-first=" << m_renderIdentityChanges << '\n';
    out << "First nonzero render serial has no pre-window baseline; later serials must increase.\n";
    out << "CPU culling admission observations=" << m_admissionObserved
        << " saturated=" << m_visibilitySaturated << '\n';
    if (m_admissionObserved != 0) {
        const auto report = [&out](const char* label, const AdmissionRange& range) {
            out << "  " << label << " sum=" << range.sum << " min=" << range.min
                << " max=" << range.max << '\n';
        };
        report("candidate-draws", m_candidateDraws);
        report("candidate-indices", m_candidateIndices);
        report("admitted-indirect-draws", m_admittedIndirectDraws);
        report("direct-fallback-draws", m_directFallbackDraws);
        report("policy-bypass-draws", m_policyBypassDraws);
        out << "  capacity min=" << m_cullingCapacity.min << " max=" << m_cullingCapacity.max << '\n';
    }
    out << "Admission is CPU classification for each current accepted render observation; "
           "direct fallback includes zero-capacity policy. Candidate indices may already be saturated by the engine.\n";
    if (m_renderIdentityKnown) {
        const auto& s = m_firstRenderIdentity;
        out << "First render identity: serial=" << s.submissionSerial
            << " swapchain-generation=" << s.swapchainGeneration
            << " target-generation=" << s.targetGeneration
            << " desktop=" << s.desktop << " retained=" << s.usesRetainedGeneration
            << " views=" << s.viewCount << " surface=" << s.surfaceExtent.width << 'x' << s.surfaceExtent.height << '\n';
        for (std::size_t i = 0; i < s.outputExtents.size() && i < s.viewCount; ++i) {
            const auto& encoding = s.outputEncodings[i];
            out << "  view " << i << ": output=" << s.outputExtents[i].width << 'x' << s.outputExtents[i].height
                << " scene=" << s.sceneExtents[i].width << 'x' << s.sceneExtents[i].height
                << " opaque-samples=" << s.sceneSamples[i] << " translucent-samples=" << s.translucentSamples[i]
                << " output-format=" << encoding.nativeColorFormat
                << " shader-srgb=" << encoding.shaderSrgbEncode
                << " attachment-srgb-known=" << encoding.attachmentSrgbEncodeKnown
                << " attachment-srgb=" << encoding.attachmentSrgbEncode << '\n';
        }
        if (s.viewCount > s.outputExtents.size()) out << "  additional view details unavailable\n";
    } else out << "First render identity: missing\n";
    out << "GPU timing status by measured call:";
    for (std::size_t i = 0; i < m_gpuStatuses.size(); ++i)
        out << ' ' << mgfx::vk::gpuTimingStatusName(static_cast<mgfx::vk::GpuTimingStatus>(i)) << '=' << m_gpuStatuses[i];
    out << " unknown=" << m_unknownGpuStatus << '\n';
    out << "GPU accepted=" << m_gpuAccepted
        << " uninstrumented-submissions=" << (m_submitted >= m_gpuAccepted ? m_submitted - m_gpuAccepted : 0)
        << " first-id=" << m_firstGpuAccepted
        << " last-id=" << m_lastGpuAccepted << " acceptance-order-anomalies=" << m_gpuAcceptanceAnomalies
        << " retired=" << m_gpuRetired << " available-valid=" << m_gpuAvailable
        << " invalid=" << m_gpuInvalid << " unavailable=" << m_gpuUnavailable
        << " unobserved=" << (m_gpuAccepted >= m_gpuRetired ? m_gpuAccepted - m_gpuRetired : 0)
        << " outside-window=" << m_gpuOutOfWindow
        << " duplicate-or-out-of-order=" << m_gpuDuplicateOrOutOfOrder
        << " differing-from-first-identity=" << m_gpuIdentityChanges << '\n';
    out << "Eligible retired GPU sample CPU pass selections: valid=" << m_retiredSelectionKnown
        << " missing-or-invalid=" << m_retiredSelectionMissing
        << " valid-with-generic-culling-draws=" << m_retiredSelectionGenericCulling << '\n';
    out << "Retired selections belong to their own GPU-timing submissions; neither they nor admission counts prove GPU dispatch or draws.\n";
    if (m_gpuIdentityKnown) {
        const auto& id = m_firstGpuIdentity;
        out << "First GPU identity: renderer=" << id.workload.renderer
            << " quality-tier=" << id.workload.qualityTier << " views=" << id.workload.views
            << " scene=" << id.workload.sceneWidth << 'x' << id.workload.sceneHeight
            << " presentation=" << id.presentation << " extent=" << id.width << 'x' << id.height << '\n';
        const auto& recipe = id.workload.renderRecipe;
        if (recipe.known)
            out << "  admitted-path=" << (recipe.direct() ? "direct-forward" : "hdr-composite")
                << " admitted-samples=" << recipe.presentation.samples
                << " scene-color-format=" << recipe.sceneColorFormat
                << " scene-depth-format=" << recipe.sceneDepthFormat
                << " output-format=" << recipe.outputColorFormat
                << " bloom=" << recipe.bloomEnabled << " auto-exposure=" << recipe.autoExposureEnabled
                << " stage-layout=" << mgfx::vk::gpuStageLayoutName(recipe) << '\n';
        else out << "  admitted-gpu-recipe=unknown\n";
    } else out << "First GPU identity: missing\n";
    distribution(out, "GPU whole command interval, compatible identity", m_gpuSeconds);
    out << "GPU timestamps measure a command interval, not physical display, compositor time, or throughput; pending tails remain unobserved.\n";
    out << "Coverage: sample-capacity=" << capacity << " capacity-exceeded=" << m_capacityExceeded
        << " render-homogeneous=" << (m_renderIdentityKnown && m_renderMissingOrStale == 0 && m_renderIdentityChanges == 0)
        << " gpu-homogeneous=" << (m_gpuIdentityKnown && m_gpuIdentityChanges == 0)
        << "; missing, invalid, incompatible, unobserved, or capacity-limited samples leave distributions incomplete.\n";
}

} // namespace quest3_room
