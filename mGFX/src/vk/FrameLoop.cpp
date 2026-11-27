// FrameLoop.cpp — per-frame acquire/record/submit/present.

#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/FramePresentationPolicy.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/XRSwapchain.h"

#include <algorithm>
#include <chrono>
#include <cassert>
#include <cstring>
#include <limits>
#include <new>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>

namespace mgfx::vk {

namespace {

constexpr std::uint64_t kAcquireTimeoutNanoseconds = 16'000'000;

double nowSeconds() {
    using clock = std::chrono::steady_clock;
    static const auto start = clock::now();
    return std::chrono::duration<double>(clock::now() - start).count();
}

// Optional slow-attempt trace. The fixed 33ms threshold is a diagnostic trigger,
// not a refresh-rate budget or proof of device performance.
bool frameTraceEnabled() {
    static const bool on = std::getenv("MGFX_FRAME_TRACE") != nullptr;
    return on;
}

bool frameTimingEnabled() {
    static const bool on = std::getenv("MGFX_FRAME_TIMING") != nullptr;
    return on;
}

class [[maybe_unused]] XRFrameGuard {
public:
    explicit XRFrameGuard(XRSwapchain* swapchain) : m_swapchain(swapchain) {}
    ~XRFrameGuard() {
        if (m_active && m_swapchain) m_swapchain->endFrame();
    }

    [[maybe_unused]] void begin() {
        if (!m_swapchain) return;
        m_swapchain->waitFrame();
        m_swapchain->beginFrame();
        m_active = true;
    }

    [[maybe_unused]] void end() {
        if (!m_active || !m_swapchain) return;
        m_swapchain->endFrame();
        m_active = false;
    }

private:
    XRSwapchain* m_swapchain = nullptr;
    bool m_active = false;
};

// Declared before native scopes so finalization observes their cleanup too.
// It cannot change native/session policy and allocates no diagnostic storage.
class FrameAttemptScope {
public:
    FrameAttemptScope(FrameTimingSample& sample, bool& active, bool trace) noexcept
        : m_sample(sample), m_active(active), m_trace(trace),
          m_exceptions(std::uncaught_exceptions()) {
        m_active = true;
        m_sample = {};
        m_sample.attempted = true;
        m_sample.sampled = frameTimingDiagnosticsEnabled() || frameTimingEnabled();
        if (m_sample.sampled) m_start = FrameCpuClock::now();
    }

    ~FrameAttemptScope() noexcept {
        m_active = false;
        m_sample.interrupted = std::uncaught_exceptions() > m_exceptions;
        if (!m_sample.sampled) return;
        m_sample.attemptSeconds =
            std::chrono::duration<double>(FrameCpuClock::now() - m_start).count();
        const auto seconds = [&](FrameCpuPhase phase) {
            return m_sample.phase(phase).seconds;
        };
        m_sample.fenceWaitSeconds = seconds(FrameCpuPhase::FenceWait);
        m_sample.acquireSeconds = seconds(FrameCpuPhase::TransportAcquire);
        m_sample.prepareSeconds = seconds(FrameCpuPhase::CommandBegin);
        m_sample.recordSeconds = seconds(FrameCpuPhase::RecordCallback);
        m_sample.submitSeconds = seconds(FrameCpuPhase::SubmitPreparation) +
                                 seconds(FrameCpuPhase::QueueSubmit) +
                                 seconds(FrameCpuPhase::SubmitCommit);
        m_sample.presentSeconds = seconds(FrameCpuPhase::PresentRetirement) +
                                  seconds(FrameCpuPhase::TransportPresent) +
                                  seconds(FrameCpuPhase::PresentRecovery);
        if (!m_trace || m_sample.attemptSeconds <= 0.033) return;
        std::fprintf(stderr,
            "[mgfx frame-trace] attempt %.1fms: recorded=%s submitted=%s "
            "outcome=%d interrupted=%s\n",
            m_sample.attemptSeconds * 1000.0,
            m_sample.commandsRecorded ? "yes" : "no",
            m_sample.submitted ? "yes" : "no",
            m_sample.outcomeKnown ? static_cast<int>(m_sample.outcome) : -1,
            m_sample.interrupted ? "yes" : "no");
        for (std::size_t i = 0; i < kFrameCpuPhaseCount; ++i) {
            const auto& phase = m_sample.phases[i];
            if (phase.entered == 0) continue;
            std::fprintf(stderr, "  %s %.2fms (%u/%u completed visits)\n",
                frameCpuPhaseName(static_cast<FrameCpuPhase>(i)),
                phase.seconds * 1000.0, phase.completed, phase.entered);
        }
    }

    FrameAttemptScope(const FrameAttemptScope&) = delete;
    FrameAttemptScope& operator=(const FrameAttemptScope&) = delete;

private:
    FrameTimingSample& m_sample;
    bool& m_active;
    bool m_trace;
    int m_exceptions;
    FrameCpuClock::time_point m_start{};
};

}  // namespace

FrameLoop::FrameLoop(Context& ctx, Swapchain& swap)
    : FrameLoop(ctx, swap, CreateInfo{}) {}

FrameLoop::FrameLoop(Context& ctx, Swapchain& swap, const CreateInfo& info)
    : m_ctx(&ctx), m_swap(&swap),
      m_transport(PresentationTransport::DesktopWsi),
      m_compositorDepthFormat(info.compositorDepthFormat),
      m_framesInFlight(info.framesInFlight),
      m_submissionBudget(info.submissionBudget),
      m_desktopAcquireWaitStageMask(info.desktopAcquireWaitStageMask),
      m_captures(info.framesInFlight ? info.framesInFlight : 1),
      m_requestedCompositorDepthFormat(info.compositorDepthFormat) {
    initializeCadence(info);
}

FrameLoop::FrameLoop(Context& ctx, XRSwapchain& compositor)
    : FrameLoop(ctx, compositor, CreateInfo{}) {}

FrameLoop::FrameLoop(Context& ctx, XRSwapchain& compositor, const CreateInfo& info)
    : m_ctx(&ctx), m_xrCompositor(&compositor),
      m_transport(PresentationTransport::OpenXrCompositor),
      m_compositorDepthFormat(info.compositorDepthFormat),
      m_framesInFlight(info.framesInFlight),
      m_submissionBudget(info.submissionBudget),
      m_captures(info.framesInFlight ? info.framesInFlight : 1),
      m_requestedCompositorDepthFormat(info.compositorDepthFormat) {
    if (!ctx.hasXR() || ctx.xrSwapchain() != &compositor) {
        throw std::invalid_argument(
            "FrameLoop OpenXR transport must use the Context-owned XRSwapchain");
    }
    initializeCadence(info);
}

void FrameLoop::initializeCadence(const CreateInfo& info) {
    if (m_framesInFlight == 0) m_framesInFlight = 1;
    if (m_transport == PresentationTransport::DesktopWsi && !m_swap) {
        throw std::invalid_argument("FrameLoop desktop transport requires a Swapchain");
    }
    if (m_transport == PresentationTransport::DesktopWsi &&
        m_desktopAcquireWaitStageMask == VK_PIPELINE_STAGE_2_NONE) {
        throw std::invalid_argument(
            "FrameLoop desktop transport requires a non-zero acquire wait stage");
    }
    if (m_transport == PresentationTransport::OpenXrCompositor && !m_xrCompositor) {
        throw std::invalid_argument("FrameLoop OpenXR transport requires an XRSwapchain");
    }

    // Desktop WSI contributes one mandatory acquire wait and present signal.
    // OpenXR runtime images are acquired by Engine and handed back through the
    // bounded submit-commit channel, so its queue submit has no implicit WSI
    // semaphore pair. Reserve once for the worst configured transport.
    m_externalWaits.reserve(m_submissionBudget.maxExternalSemaphores);
    m_externalSignals.reserve(m_submissionBudget.maxExternalSemaphores);
    const std::size_t transportSemaphoreCount = usesDesktopWsi() ? 1U : 0U;
    const std::size_t submitCapacity =
        static_cast<std::size_t>(m_submissionBudget.maxExternalSemaphores) +
        transportSemaphoreCount;
    m_submitWaitInfos.reserve(submitCapacity);
    m_submitSignalInfos.reserve(submitCapacity);
    m_submitCommits.reserve(m_submissionBudget.maxCommitCallbacks);
    m_inlineSubmitCommitSlots.resize(m_submissionBudget.maxCommitCallbacks);

    try {
        allocatePerFrameResources();
        const char* gpuTimingEnvironment = std::getenv("MGFX_GPU_TIMING");
        initializeGpuTiming(info.gpuTiming ||
            (gpuTimingEnvironment && std::strcmp(gpuTimingEnvironment, "1") == 0));
    } catch (...) {
        destroyPerFrameResources();
        throw;
    }
}

std::uint64_t FrameLoop::allocateGpuTimingRendererId() {
    if (m_gpuRendererId == UINT64_MAX) {
        throw std::overflow_error("FrameLoop GPU renderer identity exhausted");
    }
    return ++m_gpuRendererId;
}

void FrameLoop::initializeGpuTiming(bool requested) {
    if (!requested) return;
    m_gpuTimingStatus = GpuTimingStatus::Unsupported;
    auto& device = m_ctx->device();
    try {
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device.physical(), &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(device.physical(), &count, families.data());
        const auto graphics = device.queueFamilies().graphics;
        if (graphics < count) {
            m_gpuTimestampCapabilities = {
                families[graphics].timestampValidBits,
                device.properties().limits.timestampPeriod};
        }
        m_writeTimestamp = reinterpret_cast<PFN_vkCmdWriteTimestamp2>(
            vkGetDeviceProcAddr(device.logical(), "vkCmdWriteTimestamp2"));
        if (m_writeTimestamp && m_gpuTimestampCapabilities.supported() &&
            m_framesInFlight <= UINT32_MAX / kGpuQueriesPerSlot) {
            m_gpuTimingSlots.resize(m_framesInFlight);
            VkQueryPoolCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = m_framesInFlight * kGpuQueriesPerSlot;
            VkQueryPool candidate = VK_NULL_HANDLE;
            const VkResult result = vkCreateQueryPool(
                device.logical(), &info, nullptr, &candidate);
            if (result == VK_ERROR_DEVICE_LOST) {
                throwVk("vkCreateQueryPool(GPU timing)", result, __FILE__, __LINE__);
            }
            m_gpuTimingStatus = result == VK_SUCCESS
                ? GpuTimingStatus::Ready : GpuTimingStatus::AllocationFailed;
            if (result == VK_SUCCESS) m_gpuQueryPool = candidate;
        }
    } catch (const std::bad_alloc&) {
        // Optional diagnostics must not reject an otherwise valid renderer.
        m_gpuTimingStatus = GpuTimingStatus::AllocationFailed;
    }
    if (m_gpuTimingStatus != GpuTimingStatus::Ready) m_gpuTimingSlots.clear();
    std::fprintf(stderr, "[mgfx] GPU renderer timing: %s (%u slots, %u valid bits)\n",
                 gpuTimingStatusName(m_gpuTimingStatus), m_framesInFlight,
                 m_gpuTimestampCapabilities.validBits);
}

void FrameLoop::writeGpuStageTimestamp(VkCommandBuffer cmd, GpuStageMarker stage) noexcept {
    writeGpuBoundaryTimestamp(cmd, static_cast<std::uint32_t>(stage));
}

void FrameLoop::writeGpuBoundaryTimestamp(VkCommandBuffer cmd, std::uint32_t stageIdx) noexcept {
    if (!m_recording || m_gpuTimingStatus != GpuTimingStatus::Ready ||
        !m_gpuQueryPool || !m_writeTimestamp ||
        stageIdx >= kGpuBoundaryCount) {
        return;
    }
    const std::uint32_t bit = (1u << stageIdx);
    if ((m_gpuCurrentFrameStageMask & bit) != 0) return;
    m_gpuCurrentFrameStageMask |= bit;
    m_writeTimestamp(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                     m_gpuQueryPool,
                     m_currentFrame * kGpuQueriesPerSlot + 2u + stageIdx);
}

VkResult FrameLoop::collectGpuTiming(std::uint32_t slot) noexcept {
    if (!m_gpuQueryPool || slot >= m_gpuTimingSlots.size() ||
        !m_gpuTimingSlots[slot].pending()) return VK_SUCCESS;
    const auto recorded = m_gpuTimingSlots[slot].recordedMarkers();
    const bool readStages = m_gpuTimingSlots[slot].allStageMarkersRecorded();
    // Each query returns a 64-bit (value, availability) pair. The slot fence
    // already retired the submitted reset/markers; WAIT_BIT is unnecessary.
    struct QueryResult { std::uint64_t ticks = 0, available = 0; } results[2]{};
    const VkResult result = vkGetQueryPoolResults(
        m_ctx->device().logical(), m_gpuQueryPool, slot * kGpuQueriesPerSlot, 2,
        sizeof(results), results, sizeof(QueryResult),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    m_lastTimingSample.retiredGpu = m_gpuTimingSlots[slot].retire(
        result == VK_SUCCESS && results[0].available && results[1].available,
        results[0].ticks, results[1].ticks, m_gpuTimestampCapabilities);
    if (result == VK_SUCCESS && m_lastTimingSample.retiredGpu.available && readStages) {
        QueryResult stageResults[kGpuStageMarkerCount]{};
        const bool direct = m_lastTimingSample.retiredGpu.identity.workload.renderRecipe.direct();
        const auto count = direct ? 2u : static_cast<std::uint32_t>(kGpuStageMarkerCount);
        const VkResult stageStatus = vkGetQueryPoolResults(
            m_ctx->device().logical(), m_gpuQueryPool,
            slot * kGpuQueriesPerSlot + 2u,
            count,
            count * sizeof(QueryResult), stageResults, sizeof(QueryResult),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        VkResult tailStatus = VK_SUCCESS;
        if (direct) {
            tailStatus = vkGetQueryPoolResults(
                m_ctx->device().logical(), m_gpuQueryPool,
                slot * kGpuQueriesPerSlot + 2u +
                    static_cast<std::uint32_t>(GpuStageMarker::CompositionAndHudEnd), 1,
                sizeof(QueryResult), &stageResults[3], sizeof(QueryResult),
                VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        }
        if (stageStatus == VK_SUCCESS && tailStatus == VK_SUCCESS &&
            stageResults[0].available && stageResults[1].available &&
            (direct || stageResults[2].available) && stageResults[3].available) {
            const std::uint64_t stageTicks[kGpuStageMarkerCount] = {
                stageResults[0].ticks, stageResults[1].ticks,
                stageResults[2].ticks, stageResults[3].ticks,
            };
            GpuTimingSlot::populateStages(
                m_lastTimingSample.retiredGpu, results[0].ticks,
                stageTicks, m_gpuTimestampCapabilities);
        }
    }
    for (std::uint32_t view = 0; view < kGpuBloomViews; ++view) {
        const auto begin = bloomBoundary(view, false);
        const auto pairMask = 3u << begin;
        auto& sample = m_lastTimingSample.retiredGpu;
        if ((recorded & pairMask) != pairMask) continue;
        sample.bloom.recordedMask |= 1u << view;
        if (!sample.available) continue;
        QueryResult pair[2]{};
        const auto status = vkGetQueryPoolResults(
            m_ctx->device().logical(), m_gpuQueryPool,
            slot * kGpuQueriesPerSlot + 2u + begin, 2,
            sizeof(pair), pair, sizeof(QueryResult),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (status == VK_SUCCESS && pair[0].available && pair[1].available)
            GpuTimingSlot::populateBloom(sample, view, pair[0].ticks, pair[1].ticks,
                                        m_gpuTimestampCapabilities);
    }
    if (result != VK_SUCCESS && result != VK_NOT_READY) {
        if (m_gpuTimingStatus != GpuTimingStatus::ReadFailed) {
            std::fprintf(stderr, "[mgfx] GPU renderer timing disabled after query read (%d)\n",
                         static_cast<int>(result));
        }
        m_gpuTimingStatus = GpuTimingStatus::ReadFailed;
        m_lastTimingSample.gpuTimingStatus = m_gpuTimingStatus;
    }
    return result;
}

FrameLoop::~FrameLoop() {
    // renderDone semaphores are WSI inputs. Retire presentation-engine use
    // before destroying them when maintenance1 evidence is available.
    if (m_ctx && m_swap && m_ctx->device().logical() != VK_NULL_HANDLE &&
        m_ctx->device().waitIdleChecked() == VK_SUCCESS) {
        (void)m_swap->retirePresentationsChecked();
    }
    destroyPerFrameResources();
}

void FrameLoop::allocatePerFrameResources() {
    auto& dev = m_ctx->device();

    VkCommandPoolCreateInfo pci{};
    pci.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = dev.queueFamilies().graphics;
    VK_CHECK(vkCreateCommandPool(dev.logical(), &pci, nullptr, &m_cmdPool));

    m_cmdBuffers.resize(m_framesInFlight);
    VkCommandBufferAllocateInfo cbi{};
    cbi.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool        = m_cmdPool;
    cbi.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = m_framesInFlight;
    VK_CHECK(vkAllocateCommandBuffers(dev.logical(), &cbi, m_cmdBuffers.data()));

    // Fences throttle the transport-neutral command cadence. WSI additionally
    // owns acquire/present binary semaphores; OpenXR does not manufacture
    // fake WSI synchronization because runtime-image ownership is settled by
    // the XR acquire/wait/release API plus FrameLoop submit commits.
    if (usesDesktopWsi()) {
        m_imageReadySemaphores.resize(m_framesInFlight);
        m_renderDoneSemaphores.resize(m_swap->imageCount());
    }
    m_inFlightFences.resize(m_framesInFlight);
    m_frameSlotSubmissionSerials.assign(m_framesInFlight, 0U);
    m_captureBuffers.resize(m_framesInFlight);

    VkSemaphoreCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (std::uint32_t i = 0; i < m_framesInFlight; ++i) {
        if (usesDesktopWsi()) {
            VK_CHECK(vkCreateSemaphore(
                dev.logical(), &sci, nullptr, &m_imageReadySemaphores[i]));
        }
        VK_CHECK(vkCreateFence(dev.logical(), &fci, nullptr, &m_inFlightFences[i]));
    }
    if (usesDesktopWsi()) {
        for (auto& semaphore : m_renderDoneSemaphores) {
            VK_CHECK(vkCreateSemaphore(dev.logical(), &sci, nullptr, &semaphore));
        }
        m_renderDoneSwapchainGeneration = m_swap->generation();
    }
}

void FrameLoop::destroyPerFrameResources() noexcept {
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    if (dev == VK_NULL_HANDLE) return;

    if (m_gpuQueryPool) {
        vkDestroyQueryPool(dev, m_gpuQueryPool, nullptr);
        m_gpuQueryPool = VK_NULL_HANDLE;
    }
    m_gpuTimingSlots.clear();

    for (auto s : m_imageReadySemaphores) if (s) vkDestroySemaphore(dev, s, nullptr);
    for (auto s : m_renderDoneSemaphores) if (s) vkDestroySemaphore(dev, s, nullptr);
    for (auto f : m_inFlightFences)       if (f) vkDestroyFence(dev, f, nullptr);
    m_imageReadySemaphores.clear();
    m_renderDoneSemaphores.clear();
    m_renderDoneSwapchainGeneration = 0;
    m_inFlightFences.clear();
    m_frameSlotSubmissionSerials.clear();
    m_lastSubmittedSerial = 0;
    m_completedSubmissionSerial = 0;

    if (m_cmdPool) { vkDestroyCommandPool(dev, m_cmdPool, nullptr); m_cmdPool = VK_NULL_HANDLE; }
    m_cmdBuffers.clear();
    m_captureBuffers.clear();
}

void FrameLoop::rebuildRenderDoneSemaphores(bool queueSubmissionAccepted) {
    if (!usesDesktopWsi() || !m_swap) {
        throw std::logic_error("render-done semaphores belong only to desktop WSI");
    }
    // Construct the complete image-indexed synchronization generation before
    // publishing it. A failed allocation therefore leaves the prior vector
    // intact and visibly stale instead of exposing a partially built adapter.
    auto dev = m_ctx->device().logical();
    std::vector<VkSemaphore> candidate(m_swap->imageCount(), VK_NULL_HANDLE);

    VkSemaphoreCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (auto& semaphore : candidate) {
        const VkResult result = vkCreateSemaphore(dev, &sci, nullptr, &semaphore);
        if (result != VK_SUCCESS) {
            for (auto created : candidate) {
                if (created) vkDestroySemaphore(dev, created, nullptr);
            }
            if (result == VK_ERROR_DEVICE_LOST) {
                latchPresentationFault(PresentationFaultKind::DeviceLost,
                                       PresentationFaultStage::Recreate, result,
                                       queueSubmissionAccepted);
            }
            throwVk("vkCreateSemaphore(renderDone)", result, __FILE__, __LINE__);
        }
    }

    m_renderDoneSemaphores.swap(candidate);
    m_renderDoneSwapchainGeneration = m_swap->generation();
    for (auto oldSemaphore : candidate) {
        if (oldSemaphore) vkDestroySemaphore(dev, oldSemaphore, nullptr);
    }
}

bool FrameLoop::renderDoneSemaphoresMatchSwapchain() const noexcept {
    return m_swap && m_swap->handle() != VK_NULL_HANDLE &&
           m_renderDoneSwapchainGeneration == m_swap->generation() &&
           m_renderDoneSemaphores.size() == m_swap->imageCount();
}

mgfx::PresentationSurfaceState FrameLoop::presentationSurfaceState() const noexcept {
    if (usesDesktopWsi() && m_swap) {
        return {
            .generation = m_swap->generation(),
            .extent = m_swap->extent(),
            .colorFormat = m_swap->colorFormat(),
            .depthFormat = m_swap->depthFormat(),
        };
    }
    if (usesOpenXrCompositor() && m_xrCompositor) {
        return {
            .generation = m_xrCompositor->generation(),
            .extent = m_xrCompositor->extent(),
            .colorFormat = m_xrCompositor->colorFormat(),
            .depthFormat = m_compositorDepthFormat,
        };
    }
    return {};
}

void FrameLoop::setOpenXrCompositorDepthFormat(VkFormat depthFormat) noexcept {
    if (m_transport == PresentationTransport::OpenXrCompositor &&
        depthFormat != VK_FORMAT_UNDEFINED) {
        m_compositorDepthFormat = depthFormat;
    }
}

VkImageView FrameLoop::desktopDepthImageView() const noexcept {
    return m_swap ? m_swap->depthImageView() : VK_NULL_HANDLE;
}

void FrameLoop::latchPresentationFault(PresentationFaultKind kind,
                                       PresentationFaultStage stage,
                                       VkResult result,
                                       bool queueSubmissionAccepted) noexcept {
    // Device loss dominates surface loss because it invalidates the larger
    // ownership domain. Otherwise preserve the first fault stage as the most
    // useful explanation of where recovery became necessary.
    if (m_presentationFault.kind == PresentationFaultKind::DeviceLost) return;
    if (m_presentationFault.active() && kind != PresentationFaultKind::DeviceLost) return;
    m_presentationFault = {
        .kind = kind,
        .stage = stage,
        .result = result,
        .queueSubmissionAccepted = queueSubmissionAccepted,
        .surfaceGeneration = m_ctx ? m_ctx->surfaceGeneration() : 0,
        .presentationGeneration = presentationSurfaceState().generation,
        .swapchainGeneration = m_swap ? m_swap->generation() : 0,
    };
    if (kind == PresentationFaultKind::DeviceLost) {
        m_captures.stop(CaptureStatus::Failed);
    }
}

std::optional<FrameOutcome> FrameLoop::requiredRecoveryOutcome() const noexcept {
    switch (m_presentationFault.kind) {
        case PresentationFaultKind::SurfaceLost:
            return FrameOutcome::SurfaceReplacementRequired;
        case PresentationFaultKind::DeviceLost:
            return FrameOutcome::DeviceReconstructionRequired;
        case PresentationFaultKind::None:
            return std::nullopt;
    }
    return std::nullopt;
}

void FrameLoop::collectCompletedCaptures() {
    // A submitted readback may complete while presentation is suspended.
    // Poll every slot without waiting; queued (not submitted) requests remain.
    for (std::size_t slot = 0; slot < m_captureBuffers.size(); ++slot) {
        if (!m_captures.submitted(slot)) continue;
        const VkResult status = vkGetFenceStatus(
            m_ctx->device().logical(), m_inFlightFences[slot]);
        if (status == VK_NOT_READY) continue;
        if (status == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::CapturePoll, status);
            return;
        }
        if (status != VK_SUCCESS) {
            throwVk("vkGetFenceStatus", status, __FILE__, __LINE__);
        }
        m_captures.complete(slot, m_captureBuffers[slot]
            ? static_cast<const std::uint8_t*>(m_captureBuffers[slot]->mapped())
            : nullptr);
    }
}

VkResult FrameLoop::retireFrameSubmissionsForSwapchainRecreation() noexcept {
    if (!m_ctx || m_inFlightFences.empty()) return VK_SUCCESS;
    const VkDevice device = m_ctx->device().logical();
    if (device == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;

    const VkResult result = vkWaitForFences(
        device, static_cast<std::uint32_t>(m_inFlightFences.size()),
        m_inFlightFences.data(), VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS) return result;

    for (std::size_t slot = 0; slot < m_frameSlotSubmissionSerials.size(); ++slot) {
        const std::uint64_t serial = m_frameSlotSubmissionSerials[slot];
        if (serial != 0U) {
            m_completedSubmissionSerial = std::max(m_completedSubmissionSerial, serial);
            m_frameSlotSubmissionSerials[slot] = 0U;
        }
        if (slot < m_captureBuffers.size() && m_captures.submitted(slot)) {
            m_captures.complete(slot, m_captureBuffers[slot]
                ? static_cast<const std::uint8_t*>(m_captureBuffers[slot]->mapped())
                : nullptr);
        }
    }
    return VK_SUCCESS;
}

bool FrameLoop::tryRecreateSwapchain(bool queueSubmissionAccepted) {
    if (!usesDesktopWsi() || !m_swap) return false;
    m_swapchainRecreationPending = true;
    try {
        if (m_swap->handle() != VK_NULL_HANDLE) {
            const VkResult retirement = retireFrameSubmissionsForSwapchainRecreation();
            if (retirement == VK_ERROR_DEVICE_LOST) {
                latchPresentationFault(PresentationFaultKind::DeviceLost,
                                       PresentationFaultStage::Recreate, retirement,
                                       queueSubmissionAccepted);
                return false;
            }
            if (retirement != VK_SUCCESS) {
                throwVk("vkWaitForFences(swapchain retirement)", retirement, __FILE__, __LINE__);
            }
        }
        if (!m_swap->recreateAfterFrameRetirement()) return false;
        // WSI has already published a new generation. If synchronization
        // allocation fails, the next admission retries only that adapter.
        m_swapchainRecreationPending = false;
        rebuildRenderDoneSemaphores(queueSubmissionAccepted);
    } catch (const VulkanError& error) {
        if (error.result() == VK_ERROR_SURFACE_LOST_KHR) {
            latchPresentationFault(PresentationFaultKind::SurfaceLost,
                                   PresentationFaultStage::Recreate, error.result(),
                                   queueSubmissionAccepted);
            return false;
        }
        if (error.result() == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::Recreate, error.result(),
                                   queueSubmissionAccepted);
            return false;
        }
        throw;
    }
    return true;
}

FrameLoop::SubmissionCompletionPoll FrameLoop::pollSubmissionCompletion(
        std::uint64_t serial) noexcept {
    using Result = SubmissionCompletionPoll;
    if (m_presentationFault.kind == PresentationFaultKind::DeviceLost)
        return Result::DeviceLost;
    if (m_frameFailed || m_frameActive || m_presentationFault.active() ||
        (m_queueSubmissionAttempted && !m_queueSubmissionAccepted) ||
        m_captures.retirementStarted())
        return Result::Unavailable;
    if (serial > m_lastSubmittedSerial) return Result::InvalidSerial;
    if (serial == 0U || serial <= m_completedSubmissionSerial) return Result::Complete;
    if (!m_ctx || m_ctx->device().logical() == VK_NULL_HANDLE)
        return Result::Unavailable;

    for (std::size_t slot = 0; slot < m_frameSlotSubmissionSerials.size(); ++slot) {
        if (m_frameSlotSubmissionSerials[slot] != serial) continue;
        if (slot >= m_inFlightFences.size() || m_inFlightFences[slot] == VK_NULL_HANDLE)
            return Result::Unavailable;
        const VkResult status = vkGetFenceStatus(m_ctx->device().logical(), m_inFlightFences[slot]);
        if (status == VK_NOT_READY) return Result::Pending;
        if (status == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::FrameFence, status);
            return Result::DeviceLost;
        }
        if (status != VK_SUCCESS) return Result::Unavailable;
        m_completedSubmissionSerial = std::max(m_completedSubmissionSerial, serial);
        return Result::Complete;
    }
    // No accepted-slot fence and no prior completion evidence: fail closed.
    return Result::Unavailable;
}

void FrameLoop::pollCompletedSubmissionSerials() {
    if (!m_ctx) return;
    const VkDevice device = m_ctx->device().logical();
    for (std::size_t slot = 0; slot < m_frameSlotSubmissionSerials.size(); ++slot) {
        const std::uint64_t serial = m_frameSlotSubmissionSerials[slot];
        if (serial == 0U) continue;
        const VkResult status = vkGetFenceStatus(device, m_inFlightFences[slot]);
        if (status == VK_NOT_READY) continue;
        if (status == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::FrameFence, status);
            return;
        }
        if (status != VK_SUCCESS) {
            throwVk("vkGetFenceStatus(frame)", status, __FILE__, __LINE__);
        }
        m_completedSubmissionSerial =
            std::max(m_completedSubmissionSerial, serial);
        m_frameSlotSubmissionSerials[slot] = 0U;
    }
}

std::optional<FrameOutcome> FrameLoop::preparePresentation() {
    if (m_captures.retirementStarted())
        throw std::logic_error("FrameLoop cannot render after capture shutdown");
    if (const auto recovery = requiredRecoveryOutcome()) return recovery;
    if (m_frameFailed)
        throw std::runtime_error("FrameLoop stopped after a failed frame; recreate the rendering session");
    if (m_frameActive) throw std::logic_error("FrameLoop does not support nested frames");

    pollCompletedSubmissionSerials();
    collectCompletedCaptures();
    if (const auto recovery = requiredRecoveryOutcome()) return recovery;

    if (usesOpenXrCompositor()) {
        // OpenXR owns display readiness. Do not consult host-window resize state
        // or attempt WSI recreation. Session shouldRender is a per-frame fact
        // and is handled inside drawFrameOutcome so a begun XR frame is always
        // paired with xrEndFrame by XRFrameTransaction.
        return presentationSurfaceState().drawable()
            ? std::nullopt
            : std::optional<FrameOutcome>{FrameOutcome::SkippedPresentationUnavailable};
    }

    const auto [width, height] = m_ctx->framebufferSize();
    if (width <= 0 || height <= 0) {
        m_swapchainRecreationPending = true;
        return FrameOutcome::SkippedZeroExtent;
    }

    const bool resized = m_ctx->consumeResizedFlag();
    const VkExtent2D extent = m_swap->extent();
    if (!m_swapchainRecreationPending && !resized &&
        m_swap->handle() != VK_NULL_HANDLE && extent.width != 0 && extent.height != 0) {
        if (!renderDoneSemaphoresMatchSwapchain()) {
            try {
                rebuildRenderDoneSemaphores();
            } catch (const VulkanError& error) {
                if (error.result() != VK_ERROR_DEVICE_LOST) throw;
            }
            if (const auto recovery = requiredRecoveryOutcome()) return recovery;
            return FrameOutcome::SkippedSwapchainRecreated;
        }
        return std::nullopt;
    }
    const bool recreated = tryRecreateSwapchain();
    if (const auto recovery = requiredRecoveryOutcome()) return recovery;
    return recreated
        ? std::optional<FrameOutcome>{FrameOutcome::SkippedSwapchainRecreated}
        : std::optional<FrameOutcome>{FrameOutcome::SkippedZeroExtent};
}

VkResult FrameLoop::retireForSurfaceReplacement() noexcept {
    if (m_frameActive) return VK_NOT_READY;
    if (!m_ctx || !m_swap) return VK_ERROR_INITIALIZATION_FAILED;
    if (m_presentationFault.kind == PresentationFaultKind::DeviceLost) {
        return VK_ERROR_DEVICE_LOST;
    }
    if (m_presentationFault.kind != PresentationFaultKind::SurfaceLost) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    const VkResult frameResult = retireFrameSubmissionsForSwapchainRecreation();
    if (frameResult != VK_SUCCESS) {
        if (frameResult == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::SurfaceRetirement,
                                   frameResult,
                                   m_presentationFault.queueSubmissionAccepted);
        }
        return frameResult;
    }

    const VkResult presentResult = m_swap->retirePresentationGenerationChecked();
    if (presentResult != VK_SUCCESS) {
        if (presentResult == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::SurfaceRetirement,
                                   presentResult,
                                   m_presentationFault.queueSubmissionAccepted);
        }
        return presentResult;
    }

    m_swap->releaseNativeResourcesForSurfaceReplacement();
    m_renderDoneSwapchainGeneration = 0;
    m_swapchainRecreationPending = true;
    return VK_SUCCESS;
}

bool FrameLoop::resumeAfterSurfaceReplacement() noexcept {
    if (m_frameActive || !m_swap) return false;
    if (m_presentationFault.kind == PresentationFaultKind::DeviceLost) return false;
    if (m_presentationFault.kind != PresentationFaultKind::SurfaceLost) return false;
    if (m_swap->handle() != VK_NULL_HANDLE) return false;

    m_presentationFault = {};
    m_swapchainRecreationPending = true;
    return true;
}

void FrameLoop::recordTransition(VkCommandBuffer cmd, VkImage img,
                                  VkImageLayout oldL, VkImageLayout newL,
                                  VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                  VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                                  VkImageAspectFlags aspect,
                                  std::uint32_t baseArrayLayer,
                                  std::uint32_t layerCount) {
    VkImageMemoryBarrier2 b{};
    b.sType            = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask     = srcStage;
    b.srcAccessMask    = srcAccess;
    b.dstStageMask     = dstStage;
    b.dstAccessMask    = dstAccess;
    b.oldLayout        = oldL;
    b.newLayout        = newL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image            = img;
    b.subresourceRange = { aspect, 0, 1, baseArrayLayer, layerCount };

    VkDependencyInfo di{};
    di.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers    = &b;
    vkCmdPipelineBarrier2(cmd, &di);
}

FrameOutcome FrameLoop::drawFrameOutcome(const RecordFn& record) {
    return drawFrameOutcome(record, {});
}

FrameOutcome FrameLoop::drawFrameOutcome(
    const RecordFn& record, Preparation preparation) {
    if (!record) return drawFrameOutcomeErased(nullptr, nullptr, preparation);
    return drawFrameOutcomeErased(
        static_cast<const void*>(std::addressof(record)),
        [](const void* object, const FrameContext& frame) {
            (*static_cast<const RecordFn*>(object))(frame);
        },
        preparation);
}

FrameOutcome FrameLoop::drawFrameOutcomeErased(
    const void* recordObject, RecordInvokeFn invoke) {
    return drawFrameOutcomeErased(recordObject, invoke, {});
}

FrameOutcome FrameLoop::drawFrameOutcomeErased(
    const void* recordObject, RecordInvokeFn invoke, Preparation preparation) {
    if (m_captures.retirementStarted())
        throw std::logic_error("FrameLoop cannot render after capture shutdown");
    if (m_attemptActive || m_frameActive)
        throw std::logic_error("FrameLoop does not support nested frames");

    // Reject illegal reentry before resetting evidence belonging to the caller.
    // Every admitted invocation owns one fresh attempt, including pre-record skips.
    FrameAttemptScope attemptScope(m_lastTimingSample, m_attemptActive, frameTraceEnabled());
    m_lastTimingSample.gpuTimingStatus = m_gpuTimingStatus;
    m_queueSubmissionAttempted = false;
    m_queueSubmissionAccepted = false;
    const auto finishAttempt = [&](FrameOutcome outcome) noexcept {
        m_lastTimingSample.outcome = outcome;
        m_lastTimingSample.outcomeKnown = true;
        return outcome;
    };

    // OpenXR framing belongs only to the compositor presentation transport.
    // A desktop window may still use XR-derived tracking elsewhere; that must
    // never silently change this render cadence or acquire different targets.
    XRFrameTransaction xrFrame(usesOpenXrCompositor() ? m_xrCompositor : nullptr);

    if (const auto recovery = requiredRecoveryOutcome()) return finishAttempt(*recovery);
    if (m_frameFailed) {
        throw std::runtime_error("FrameLoop stopped after a failed frame; recreate the rendering session");
    }
    {
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::PresentationAdmission);
        if (const auto skipped = preparePresentation()) return finishAttempt(*skipped);
    }
    if (preparation.handler) {
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::RendererPreparation);
        if (const auto skipped = preparation.handler(preparation.context, preparation.gpuTimingWorkload)) {
            return finishAttempt(*skipped);
        }
    }
    m_frameActive = true;
    struct FrameScope {
        FrameLoop& loop;
        int exceptions = std::uncaught_exceptions();
        ~FrameScope() noexcept {
            FramePhaseScope phase(&loop.m_lastTimingSample, FrameCpuPhase::Cleanup);
            loop.m_recording = false;
            if (std::uncaught_exceptions() > exceptions) loop.m_frameFailed = true;
            // Settle unresolved callbacks while their owners still exist.
            // After a queue attempt, false does not prove non-submission.
            loop.resolveSubmitCommits(false);
            if (loop.m_frameFailed) loop.m_captures.stop(CaptureStatus::Failed);
            loop.m_externalWaits.clear();
            loop.m_externalSignals.clear();
            loop.m_frameActive = false;
        }
    } frameScope{*this};
    auto& dev = m_ctx->device();
    auto dlog = dev.logical();

    double now = nowSeconds();
    if (!m_haveFirstFrame) {
        m_firstFrameTimeSec = now;
        m_lastFrameTimeSec = now;
        m_haveFirstFrame = true;
    }
    const double dt = now - m_lastFrameTimeSec;
    const double total = now - m_firstFrameTimeSec;
    m_lastFrameTimeSec = now;

    // 1. One fence cadence is shared by both transports.
    FramePhaseScope fencePhase(&m_lastTimingSample, FrameCpuPhase::FenceWait);
    const VkResult frameFenceResult = vkWaitForFences(
        dlog, 1, &m_inFlightFences[m_currentFrame], VK_TRUE, UINT64_MAX);
    fencePhase.finish();
    if (frameFenceResult == VK_ERROR_DEVICE_LOST) {
        latchPresentationFault(PresentationFaultKind::DeviceLost,
                               PresentationFaultStage::FrameFence, frameFenceResult);
        return finishAttempt(FrameOutcome::DeviceReconstructionRequired);
    }
    if (frameFenceResult != VK_SUCCESS) {
        throwVk("vkWaitForFences(frame)", frameFenceResult, __FILE__, __LINE__);
    }
    const std::uint64_t completedSlotSerial =
        m_frameSlotSubmissionSerials[m_currentFrame];
    if (completedSlotSerial != 0U) {
        m_completedSubmissionSerial =
            std::max(m_completedSubmissionSerial, completedSlotSerial);
        m_frameSlotSubmissionSerials[m_currentFrame] = 0U;
    }
    const VkResult gpuTimingResult = collectGpuTiming(m_currentFrame);
    if (gpuTimingResult == VK_ERROR_DEVICE_LOST) {
        latchPresentationFault(PresentationFaultKind::DeviceLost,
                               PresentationFaultStage::GpuTimingRead, gpuTimingResult);
        return finishAttempt(FrameOutcome::DeviceReconstructionRequired);
    }
    if (m_captures.submitted(m_currentFrame)) {
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::CaptureCompletion);
        m_captures.complete(m_currentFrame,
            static_cast<const std::uint8_t*>(m_captureBuffers[m_currentFrame]->mapped()));
    }

    // 2. Acquire the active presentation transport. OpenXR preparation is
    // idempotent, so a Quest host may already have prepared this exact frame
    // before simulation/tracking and FrameLoop will consume the same receipt.
    std::uint32_t imageIndex = 0;
    VkResult acquireResult = VK_SUCCESS;
    if (usesOpenXrCompositor()) {
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::TransportAcquire);
        if (!xrFrame.prepare()) {
            return finishAttempt(FrameOutcome::SkippedPresentationUnavailable);
        }
        if (!m_xrCompositor->shouldRender()) {
            return finishAttempt(FrameOutcome::SkippedPresentationUnavailable);
        }
    } else {
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::TransportAcquire);
        acquireResult = vkAcquireNextImageKHR(
            dlog, m_swap->handle(), kAcquireTimeoutNanoseconds,
            m_imageReadySemaphores[m_currentFrame], VK_NULL_HANDLE, &imageIndex);
        phase.finish();
        if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
            FramePhaseScope recoveryPhase(&m_lastTimingSample, FrameCpuPhase::AcquireRecovery);
            (void)m_ctx->consumeResizedFlag();
            const bool recreated = tryRecreateSwapchain();
            if (const auto recovery = requiredRecoveryOutcome()) return finishAttempt(*recovery);
            return finishAttempt(recreated ? FrameOutcome::SkippedSwapchainRecreated
                                           : FrameOutcome::SkippedZeroExtent);
        }
        if (acquireResult == VK_TIMEOUT || acquireResult == VK_NOT_READY) {
            return finishAttempt(FrameOutcome::SkippedImageUnavailable);
        }
        if (acquireResult == VK_ERROR_SURFACE_LOST_KHR) {
            latchPresentationFault(PresentationFaultKind::SurfaceLost,
                                   PresentationFaultStage::Acquire, acquireResult);
            return finishAttempt(FrameOutcome::SurfaceReplacementRequired);
        }
        if (acquireResult == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::Acquire, acquireResult);
            return finishAttempt(FrameOutcome::DeviceReconstructionRequired);
        }
        if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
            throwVk("vkAcquireNextImageKHR", acquireResult, __FILE__, __LINE__);
        }
    }
    // 3. Begin one command buffer regardless of presentation transport.
    FramePhaseScope commandPhase(&m_lastTimingSample, FrameCpuPhase::CommandBegin);
    VkCommandBuffer cmd = m_cmdBuffers[m_currentFrame];
    VK_CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    // RenderGraph owns image-state transitions. FrameLoop owns cadence and
    // transport synchronization only; keeping those responsibilities separate
    // is what lets the same renderer target WSI or OpenXR without a second loop.
    FrameContext fc{};
    fc.cmd = cmd;
    if (usesDesktopWsi()) {
        fc.swapchainImage = m_swap->image(imageIndex);
        fc.swapchainImageView = m_swap->imageView(imageIndex);
        fc.depthImage = m_swap->depthImage();
        fc.depthImageView = m_swap->depthImageView();
    }
    fc.extent = presentationSurfaceState().extent;
    fc.frameIndex = m_currentFrame;
    fc.imageIndex = imageIndex;
    fc.deltaSeconds = dt;
    fc.totalSeconds = total;
    fc.timing = m_lastTimingSample.sampled ? &m_lastTimingSample : nullptr;

    m_externalWaits.clear();
    m_externalSignals.clear();
    commandPhase.finish();
    const bool recordGpuTiming = invoke && m_gpuTimingStatus == GpuTimingStatus::Ready &&
                                 m_gpuSubmission != UINT64_MAX;
    m_gpuCurrentFrameStageMask = 0;
    m_gpuCurrentFrameRenderCoverage = {};
    m_gpuCurrentFrameImageFormation = {};
    m_gpuCurrentFrameSyntheticView = {};
    m_gpuCurrentFramePassSelection = {};
    m_gpuCurrentFrameGuideDrawRecording = {};
    m_captureCurrentFrameDigitalPanels = {};
    m_captureCurrentFrameEmission = {};
    m_captureCurrentFrameViewInputs = {};
    if (recordGpuTiming) {
        assert(!m_gpuTimingSlots[m_currentFrame].pending());
        const std::uint32_t baseQuery = m_currentFrame * kGpuQueriesPerSlot;
        vkCmdResetQueryPool(cmd, m_gpuQueryPool, baseQuery, kGpuQueriesPerSlot);
        m_writeTimestamp(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                             m_gpuQueryPool, baseQuery + 0);
    }
    if (invoke) {
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::RecordCallback);
        m_recording = true;
        invoke(recordObject, fc);
        m_recording = false;
    }
    // Recording supplies the exact inputs it consumed, after preparation and
    // any draw callback. Only queue acceptance below publishes this value.
    preparation.gpuTimingWorkload.imageFormation = m_gpuCurrentFrameImageFormation;
    preparation.gpuTimingWorkload.syntheticView = m_gpuCurrentFrameSyntheticView;
    if (recordGpuTiming) {
        // End before capture/readback commands; this is the renderer's command
        // interval, not screenshot work or compositor/display latency.
        const std::uint32_t baseQuery = m_currentFrame * kGpuQueriesPerSlot;
        m_writeTimestamp(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                             m_gpuQueryPool, baseQuery + 1);
    }
    FramePhaseScope submitPreparation(&m_lastTimingSample, FrameCpuPhase::SubmitPreparation);
    // Copy the current waited left eye only if its actual XR allocation has
    // transfer-source usage. The accepted-submit commit releases it after the
    // copy is queued; rendering and compositor projection remain unchanged.
    const auto surface = presentationSurfaceState();
    const bool xrCapture = usesOpenXrCompositor();
    const VkImage captureImage = xrCapture
        ? m_xrCompositor->readbackImage() : fc.swapchainImage;
    const VkExtent2D captureExtent = xrCapture ? m_xrCompositor->extent(0) : fc.extent;
    const VkImageLayout captureExit = xrCapture
        ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    const VkImageUsageFlags captureUsage = usesDesktopWsi() ? m_swap->imageUsage()
        : xrCapture && captureImage ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0;
    const VkDeviceSize bytes = m_captures.prepareReadback(
        m_currentFrame,
        {captureExtent.width, captureExtent.height, surface.colorFormat, nullptr},
        captureUsage, false,
        preparation.gpuTimingWorkload, m_captureCurrentFrameDigitalPanels, m_captureCurrentFrameEmission,
        m_captureCurrentFrameViewInputs);
    bool captureReady = bytes != 0;
    if (captureReady && (!m_captureBuffers[m_currentFrame] ||
                         m_captureBuffers[m_currentFrame]->size() < bytes)) {
        try {
            auto replacement = std::make_unique<Buffer>(
                *m_ctx, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                BufferLocation::HostReadback);
            m_captureBuffers[m_currentFrame] = std::move(replacement);
        } catch (const DeviceMemoryBudgetExceeded&) {
            captureReady = false;
        } catch (const std::bad_alloc&) {
            captureReady = false;
        } catch (const VulkanError& error) {
            if (!captureAllocationFailureRecoverable(error.result())) throw;
            captureReady = false;
        }
        if (!captureReady && !m_captures.failRecordedAllocation(m_currentFrame))
            throw std::logic_error("capture allocation refusal lost its recorded request");
    }
    if (captureReady) {
        constexpr std::uint32_t captureBaseLayer = 0u;
        constexpr std::uint32_t captureLayerCount = 1u;
        recordTransition(cmd, captureImage,
                         captureExit,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT,
                         captureBaseLayer, captureLayerCount);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, captureBaseLayer, captureLayerCount};
        region.imageExtent = {captureExtent.width, captureExtent.height, 1};
        vkCmdCopyImageToBuffer(cmd, captureImage,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               m_captureBuffers[m_currentFrame]->handle(), 1, &region);
        recordTransition(cmd, captureImage,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         captureExit,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT,
                         captureBaseLayer, captureLayerCount);
    }

    VK_CHECK(vkEndCommandBuffer(cmd));
    m_lastTimingSample.commandsRecorded = true;

    // 4. Build one queue submit. WSI contributes its acquire/present semaphore
    // pair; XR contributes no fake pair and relies on runtime image ownership
    // plus bounded external synchronization declared by render producers.
    VkCommandBufferSubmitInfo cbsi{};
    cbsi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cbsi.commandBuffer = cmd;

    m_submitWaitInfos.clear();
    m_submitSignalInfos.clear();
    if (usesDesktopWsi()) {
        VkSemaphoreSubmitInfo waitInfo{};
        waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        waitInfo.semaphore = m_imageReadySemaphores[m_currentFrame];
        // Wait only at the renderer-declared first use of the acquired image.
        // With the conservative default this is ALL_COMMANDS; MeTaDojoXR
        // narrows it to COLOR_ATTACHMENT_OUTPUT so shadow/HDR/compute work can
        // overlap WSI image availability without weakening image safety.
        waitInfo.stageMask = m_desktopAcquireWaitStageMask;
        m_submitWaitInfos.push_back(waitInfo);

        VkSemaphoreSubmitInfo signalInfo{};
        signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signalInfo.semaphore = m_renderDoneSemaphores[imageIndex];
        signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        m_submitSignalInfos.push_back(signalInfo);
    }
    m_submitWaitInfos.insert(m_submitWaitInfos.end(),
                             m_externalWaits.begin(), m_externalWaits.end());
    m_submitSignalInfos.insert(m_submitSignalInfos.end(),
                               m_externalSignals.begin(), m_externalSignals.end());

    VkSubmitInfo2 si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    si.waitSemaphoreInfoCount = static_cast<std::uint32_t>(m_submitWaitInfos.size());
    si.pWaitSemaphoreInfos = m_submitWaitInfos.empty() ? nullptr : m_submitWaitInfos.data();
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbsi;
    si.signalSemaphoreInfoCount = static_cast<std::uint32_t>(m_submitSignalInfos.size());
    si.pSignalSemaphoreInfos = m_submitSignalInfos.empty() ? nullptr : m_submitSignalInfos.data();

    if (m_lastSubmittedSerial == std::numeric_limits<std::uint64_t>::max()) {
        throw std::overflow_error("FrameLoop graphics submission serial exhausted");
    }
    const std::uint64_t submissionSerial = m_lastSubmittedSerial + 1U;

    const VkResult resetFenceResult =
        vkResetFences(dlog, 1, &m_inFlightFences[m_currentFrame]);
    if (resetFenceResult == VK_ERROR_DEVICE_LOST) {
        latchPresentationFault(PresentationFaultKind::DeviceLost,
                               PresentationFaultStage::Submit, resetFenceResult);
        return finishAttempt(FrameOutcome::DeviceReconstructionRequired);
    }
    if (resetFenceResult != VK_SUCCESS) {
        throwVk("vkResetFences(frame)", resetFenceResult, __FILE__, __LINE__);
    }
    submitPreparation.finish();
    FramePhaseScope queuePhase(&m_lastTimingSample, FrameCpuPhase::QueueSubmit);
    VkResult submitResult;
    {
        const auto queueAccess = dev.lockGraphicsQueue();
        m_queueSubmissionAttempted = true;
        submitResult = vkQueueSubmit2(
            dev.graphicsQueue(), 1, &si, m_inFlightFences[m_currentFrame]);
    }
    queuePhase.finish();
    if (submitResult == VK_ERROR_DEVICE_LOST) {
        latchPresentationFault(PresentationFaultKind::DeviceLost,
                               PresentationFaultStage::Submit, submitResult);
        return finishAttempt(FrameOutcome::DeviceReconstructionRequired);
    }
    if (submitResult != VK_SUCCESS) {
        throwVk("vkQueueSubmit2", submitResult, __FILE__, __LINE__);
    }
    m_queueSubmissionAccepted = true;
    m_lastTimingSample.submitted = true;
    m_lastSubmittedSerial = submissionSerial;
    m_frameSlotSubmissionSerials[m_currentFrame] = submissionSerial;
    if (recordGpuTiming) {
        const bool accepted = m_gpuTimingSlots[m_currentFrame].accept({
            .workload = preparation.gpuTimingWorkload,
            .submission = ++m_gpuSubmission,
            .presentation = presentationSurfaceState().generation,
            .slot = m_currentFrame,
            .width = fc.extent.width,
            .height = fc.extent.height,
            .nativeSubmissionSerial = submissionSerial,
        }, m_gpuCurrentFrameStageMask, m_gpuCurrentFrameRenderCoverage,
           m_gpuCurrentFramePassSelection, m_gpuCurrentFrameGuideDrawRecording);
        assert(accepted);
        (void)accepted;
        m_lastTimingSample.acceptedGpuSubmission = m_gpuSubmission;
    }
    {
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::SubmitCommit);
        m_captures.markSubmitted(m_currentFrame, submissionSerial);
        resolveSubmitCommits(true);
    }

    FrameOutcome outcome = FrameOutcome::SubmittedPresented;
    if (usesOpenXrCompositor()) {
        // Submit commits release all waited eye images and mark projection
        // eligibility before xrEndFrame. The copied receipt then tells us
        // whether the compositor accepted a projection layer for this frame.
        FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::TransportPresent);
        xrFrame.finish();
        outcome = (m_xrCompositor->frameReceipt().projectionSubmitted &&
                   m_xrCompositor->frameReceipt().disposition == XRFrameDisposition::Presented)
            ? FrameOutcome::SubmittedPresented
            : FrameOutcome::SubmittedPresentationSkipped;
    } else {
        VkPresentInfoKHR pi{};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &m_renderDoneSemaphores[imageIndex];
        VkSwapchainKHR sc = m_swap->handle();
        pi.swapchainCount = 1;
        pi.pSwapchains = &sc;
        pi.pImageIndices = &imageIndex;

        FramePhaseScope retirementPhase(&m_lastTimingSample, FrameCpuPhase::PresentRetirement);
        try {
            m_swap->preparePresentRetirement(pi, imageIndex);
        } catch (const VulkanError& error) {
            if (error.result() == VK_ERROR_DEVICE_LOST) {
                latchPresentationFault(PresentationFaultKind::DeviceLost,
                                       PresentationFaultStage::PresentRetirement,
                                       error.result(), true);
                return finishAttempt(FrameOutcome::DeviceReconstructionRequired);
            }
            throw;
        }
        retirementPhase.finish();
        FramePhaseScope presentPhase(&m_lastTimingSample, FrameCpuPhase::TransportPresent);
        VkResult presentResult;
        {
            const auto queueAccess = dev.lockPresentQueue();
            presentResult = vkQueuePresentKHR(dev.presentQueue(), &pi);
        }
        m_swap->completePresentRetirement(presentResult);
        presentPhase.finish();
        if (presentResult == VK_ERROR_SURFACE_LOST_KHR) {
            latchPresentationFault(PresentationFaultKind::SurfaceLost,
                                   PresentationFaultStage::Present, presentResult, true);
            m_currentFrame = (m_currentFrame + 1) % m_framesInFlight;
            return finishAttempt(FrameOutcome::SurfaceReplacementRequired);
        }
        if (presentResult == VK_ERROR_DEVICE_LOST) {
            latchPresentationFault(PresentationFaultKind::DeviceLost,
                                   PresentationFaultStage::Present, presentResult, true);
            m_currentFrame = (m_currentFrame + 1) % m_framesInFlight;
            return finishAttempt(FrameOutcome::DeviceReconstructionRequired);
        }

        const bool resized = m_ctx->consumeResizedFlag();
        const auto presentAction = resolveFramePresentAction(
            acquireResult, presentResult, resized);
        if (presentAction == FramePresentAction::Fail) {
            throwVk("vkQueuePresentKHR", presentResult, __FILE__, __LINE__);
        }
        if (presentAction == FramePresentAction::Recreate) {
            FramePhaseScope phase(&m_lastTimingSample, FrameCpuPhase::PresentRecovery);
            const bool recreated = tryRecreateSwapchain(true);
            if (const auto recovery = requiredRecoveryOutcome()) {
                m_currentFrame = (m_currentFrame + 1) % m_framesInFlight;
                return finishAttempt(*recovery);
            }
            outcome = recreated ? FrameOutcome::SubmittedSwapchainRecreated
                                : FrameOutcome::SubmittedSwapchainRecreationDeferred;
        }
    }

    m_currentFrame = (m_currentFrame + 1) % m_framesInFlight;
    return finishAttempt(outcome);
}

bool FrameLoop::drawFrame(const RecordFn& record) {
    return frameOutcomeSubmitted(drawFrameOutcome(record));
}

void FrameLoop::waitIdle() const {
    if (m_ctx) m_ctx->device().waitIdle();
}

VkResult FrameLoop::waitIdleChecked() const noexcept {
    return m_ctx ? m_ctx->device().waitIdleChecked() : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult FrameLoop::finishCaptures() noexcept {
    if (m_frameActive) return VK_NOT_READY;
    return m_captures.finishAfterRetirement(
        [this]() noexcept { return waitIdleChecked(); },
        [this](std::size_t slot) -> const std::uint8_t* {
            return m_captureBuffers[slot]
                ? static_cast<const std::uint8_t*>(m_captureBuffers[slot]->mapped())
                : nullptr;
        });
}

bool FrameLoop::enqueueExternalWait(
    VkSemaphore semaphore, VkPipelineStageFlags2 stageMask, std::uint64_t value) {
    if (!m_recording) throw std::logic_error("External waits require active frame recording");
    if (semaphore == VK_NULL_HANDLE ||
        !m_submissionBudget.acceptsExternal(m_externalWaits.size())) return false;
    VkSemaphoreSubmitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    info.semaphore = semaphore;
    info.stageMask = stageMask;
    info.value = value;
    m_externalWaits.push_back(info);
    return true;
}

bool FrameLoop::enqueueExternalSignal(
    VkSemaphore semaphore, VkPipelineStageFlags2 stageMask, std::uint64_t value) {
    if (!m_recording) throw std::logic_error("External signals require active frame recording");
    if (semaphore == VK_NULL_HANDLE ||
        !m_submissionBudget.acceptsExternal(m_externalSignals.size())) return false;
    VkSemaphoreSubmitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    info.semaphore = semaphore;
    info.stageMask = stageMask;
    info.value = value;
    m_externalSignals.push_back(info);
    return true;
}

bool FrameLoop::enqueueSubmitCommit(SubmitCommit commit) {
    if (!m_recording) throw std::logic_error("Submit callbacks require active frame recording");
    if (!commit || !m_submissionBudget.acceptsCommit(m_submitCommits.size())) return false;
    m_submitCommits.push_back(commit);
    return true;
}

void FrameLoop::resolveSubmitCommits(bool success) noexcept {
    for (const auto& commit : m_submitCommits) {
        if (commit) {
            commit.handler(commit.context, commit.payload, success);
        }
    }
    m_submitCommits.clear();
}

}  // namespace mgfx::vk
