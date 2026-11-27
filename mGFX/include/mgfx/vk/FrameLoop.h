// Declared engine baseline: mGFX-v0.2.0-alpha01 (2026-11-10).
// mgfx/vk/FrameLoop.h — one Vulkan frame cadence, multiple presentation transports.
//
// MENTAL MODEL
// ------------
// FrameLoop owns the *cadence* shared by desktop WSI and OpenXR:
//
//     wait slot fence -> acquire/prepare transport -> record -> queue submit
//       -> commit transport ownership -> present/end compositor frame
//
// Only the edge steps differ:
//   * Desktop WSI uses vkAcquireNextImageKHR + binary semaphores +
//     vkQueuePresentKHR and may recreate/replace a native surface.
//   * OpenXR prepares one XrFrame, Engine acquires the runtime eye images, and
//     submit-commit callbacks release them before xrEndFrame. No VkSwapchainKHR
//     or present queue is required.
//
// This distinction is intentional. "Context has XR" is not a presentation
// policy: a desktop host may use XR-derived tracking while still presenting to
// a window. The transport is therefore explicit at construction time.
//
// FrameContext keeps the historical desktop image fields for compatibility.
// They are null on compositor-only frames because Engine renders into the
// per-eye OpenXR images it acquires inside the record callback. `extent` and
// the presentation metadata exposed by FrameLoop are transport-neutral.
//
// Two frames in flight remain the default compromise between latency and CPU/GPU
// overlap. The slot count is configurable, but every transport uses the same
// bounded command buffers, fences, external sync queues, and submit commits.
#pragma once

#include "mgfx/vk/CaptureLifecycle.h"
#include "mgfx/vk/FrameSubmissionBudget.h"
#include "mgfx/vk/FrameTiming.h"
#include "mgfx/PresentationResourceRefresh.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <vector>

#include <vulkan/vulkan.h>

#include "mgfx/vk/FrameOutcome.h"

namespace mgfx::vk {

class Buffer;
class Context;
class Swapchain;
class XRSwapchain;

struct FrameContext {
    VkCommandBuffer cmd                = VK_NULL_HANDLE;
    VkImage         swapchainImage     = VK_NULL_HANDLE;
    VkImageView     swapchainImageView = VK_NULL_HANDLE;
    VkImage         depthImage         = VK_NULL_HANDLE;
    VkImageView     depthImageView     = VK_NULL_HANDLE;
    VkExtent2D      extent             = {0, 0};
    std::uint32_t   frameIndex         = 0;   // 0..framesInFlight-1
    std::uint32_t   imageIndex         = 0;   // 0..imageCount-1
    double          deltaSeconds       = 0.0; // since previous frame
    double          totalSeconds       = 0.0; // since first frame
    // Optional diagnostics borrowed only during the synchronous record callback.
    // Never retain this pointer in deferred work or use it as session time.
    FrameTimingSample* timing = nullptr;
};

using RecordFn = std::function<void(const FrameContext&)>;

class FrameLoop {
public:
    // Presentation transport is a construction-time ownership fact. It is not
    // inferred from "Context has XR": desktop preview may legitimately use
    // OpenXR for tracking while still presenting through WSI.
    enum class PresentationTransport : std::uint8_t {
        DesktopWsi,
        OpenXrCompositor,
    };

    enum class PresentationFaultKind : std::uint8_t {
        None,
        SurfaceLost,
        DeviceLost,
    };

    enum class PresentationFaultStage : std::uint8_t {
        None,
        Recreate,
        Acquire,
        FrameFence,
        Submit,
        PresentRetirement,
        Present,
        CapturePoll,
        SurfaceRetirement,
        GpuTimingRead,
    };

    struct PresentationFault {
        PresentationFaultKind kind = PresentationFaultKind::None;
        PresentationFaultStage stage = PresentationFaultStage::None;
        VkResult result = VK_SUCCESS;
        bool queueSubmissionAccepted = false;
        std::uint64_t surfaceGeneration = 0;
        // Generic generation used by renderer/resource owners.
        std::uint64_t presentationGeneration = 0;
        // Desktop compatibility evidence; zero for compositor-only transport.
        std::uint64_t swapchainGeneration = 0;

        [[nodiscard]] bool active() const noexcept {
            return kind != PresentationFaultKind::None;
        }
    };

    struct CreateInfo {
        std::uint32_t framesInFlight = 2;
        // XR runtime images carry color only; mGFX owns presentation-sized
        // depth/HDR targets and therefore needs one concrete depth format.
        VkFormat compositorDepthFormat = VK_FORMAT_D32_SFLOAT;
        // Generic FrameLoop clients may touch the acquired WSI image anywhere in
        // their record callback, so the safe default waits at ALL_COMMANDS.
        // Renderers with a stricter contract can name the first pipeline stage
        // that accesses the presentation image and let independent offscreen
        // work execute while image acquisition completes. Ignored for OpenXR.
        VkPipelineStageFlags2 desktopAcquireWaitStageMask =
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        // External synchronization and ownership callbacks are both bounded.
        // The generic desktop cadence requires neither, but renderers and
        // adapters may reserve callbacks or synchronization on either transport.
        // Size the budget for their finite per-frame needs.
        FrameSubmissionBudget submissionBudget{};
        // Opt-in whole renderer-command interval; never a new cadence wait.
        // MGFX_GPU_TIMING=1 also enables this for existing application roots.
        bool gpuTiming = false;
    };

    FrameLoop(Context& ctx, Swapchain& swap);
    FrameLoop(Context& ctx, Swapchain& swap, const CreateInfo& info);
    FrameLoop(Context& ctx, XRSwapchain& compositor);
    FrameLoop(Context& ctx, XRSwapchain& compositor, const CreateInfo& info);
    ~FrameLoop();
    FrameLoop(const FrameLoop&)            = delete;
    FrameLoop& operator=(const FrameLoop&) = delete;

    // Host-side admission gate for extent-owned renderer preparation. It
    // polls completed capture fences and may perform one nonblocking
    // swapchain recovery attempt, but never pumps or waits for host events.
    [[nodiscard]] std::optional<FrameOutcome> preparePresentation();

    // Advance one frame and retain every non-exceptional presentation fact.
    // A submitted/recreated result is not presentation confirmation.
    [[nodiscard]] FrameOutcome drawFrameOutcome(const RecordFn& record);

    // Non-allocating synchronous callback path for internal/host callers whose
    // callable lives for the duration of drawFrameOutcomeImmediate().
    template <class TRecord>
        requires (!std::is_same_v<std::remove_cvref_t<TRecord>, RecordFn>) &&
                 std::is_invocable_r_v<void, const TRecord&, const FrameContext&>
    [[nodiscard]] FrameOutcome drawFrameOutcomeImmediate(const TRecord& record) {
        return drawFrameOutcomeErased(
            static_cast<const void*>(std::addressof(record)),
            [](const void* object, const FrameContext& frame) {
                (*static_cast<const TRecord*>(object))(frame);
            });
    }

    // Renderer preparation runs after native admission, before frame acquisition
    // and recording. This non-owning callback adds no allocating callable channel;
    // its context must survive the synchronous drawFrameOutcome invocation.
    struct Preparation {
        // Preparation may publish workload facts only after targets commit.
        std::optional<FrameOutcome> (*handler)(void*, GpuTimingWorkload&) = nullptr;
        void* context = nullptr;
        GpuTimingWorkload gpuTimingWorkload{};
    };
    [[nodiscard]] FrameOutcome drawFrameOutcome(
        const RecordFn& record, Preparation preparation);

    // Fresh attempt facts survive skips and exceptions. Timing is opt-in;
    // submitted means queue acceptance, outcomeKnown guards the returned outcome.
    [[nodiscard]] const FrameTimingSample& lastTimingSample() const noexcept {
        return m_lastTimingSample;
    }

    // Generation-bound label allocation, independent of native submissions.
    // Failed Engine candidates may consume a label without publishing it.
    [[nodiscard]] std::uint64_t allocateGpuTimingRendererId();

    // Write one of the 4 optional per-frame GPU stage boundary timestamps
    // during active command recording when GPU timing is enabled.
    void writeGpuBoundaryTimestamp(VkCommandBuffer cmd, std::uint32_t boundary) noexcept;
    void writeGpuStageTimestamp(VkCommandBuffer cmd, GpuStageMarker stage) noexcept;

    // Publish only after the view graph records successfully. Queue acceptance
    // binds this fact to the same slot as its delayed timestamp results.
    void setRecordedViewCount(std::uint32_t views) noexcept {
        if (m_recording) m_gpuCurrentFrameRenderCoverage = {true, views};
    }
    void setRecordedImageFormation(GpuImageFormation value) noexcept {
        if (m_recording) m_gpuCurrentFrameImageFormation = value.valid() ? value : GpuImageFormation{};
    }
    void setRecordedSyntheticView(const GpuSyntheticViewRecipe& value) noexcept {
        if (m_recording) m_gpuCurrentFrameSyntheticView = value.valid() ? value : GpuSyntheticViewRecipe{};
    }
    // Capture-only draw receipt. Never participates in timing workload keys.
    void setRecordedDigitalPanels(const DigitalPanelFrameSample& value) noexcept {
        if (m_recording && m_captures.queued())
            m_captureCurrentFrameDigitalPanels = value.valid() ? value : DigitalPanelFrameSample{};
    }
    void setRecordedEmission(const EmissionFrameSample& value) noexcept {
        if (m_recording && m_captures.queued())
            m_captureCurrentFrameEmission = value.valid() ? value : EmissionFrameSample{};
    }
    void setRecordedViewInputs(const CapturedViewInputs& value) noexcept {
        if(m_recording && m_captures.queued())
            m_captureCurrentFrameViewInputs=value.valid()?value:CapturedViewInputs{};
    }
    [[nodiscard]] bool captureInputsRequested() const noexcept {return m_captures.queued();}
    void setRecordedPassSelection(GpuFramePassSelection value) noexcept {
        if (m_recording) {
            m_gpuCurrentFramePassSelection = value.valid() ? value : GpuFramePassSelection{};
        }
    }
    void setRecordedGuideDrawRecording(GpuGuideDrawRecording value) noexcept {
        if (m_recording) {
            m_gpuCurrentFrameGuideDrawRecording = value.valid() ? value : GpuGuideDrawRecording{};
        }
    }
    [[nodiscard]] bool recordedRenderInputsRequested() const noexcept {
        return m_gpuTimingStatus == GpuTimingStatus::Ready || m_captures.queued();
    }

    // Compatibility projection for existing demos. It retains the historical
    // meaning: true once queue submission occurred, false for pre-submit
    // skips/recreation. New hosts should use drawFrameOutcome().
    bool drawFrame(const RecordFn& record);

    // Native owners referenced by this frame must not be replaced until it exits.
    [[nodiscard]] bool frameActive() const noexcept { return m_frameActive; }
    [[nodiscard]] bool terminalFailure() const noexcept { return m_frameFailed; }
    [[nodiscard]] bool retirementStarted() const noexcept {
        return m_captures.retirementStarted();
    }

    // Diagnostic detail accompanying a host-recovery FrameOutcome. The fault
    // is latched until the owning presentation/device generation is replaced,
    // preventing accidental submission against invalid native state.
    [[nodiscard]] const PresentationFault& presentationFault() const noexcept {
        return m_presentationFault;
    }

    // Surface replacement is split around the Context-owned native operation:
    // retire device/presentation work and release old swapchain resources;
    // replace and validate Context's surface; then resume ordinary generation
    // construction. Neither operation pumps host events.
    [[nodiscard]] VkResult retireForSurfaceReplacement() noexcept;
    [[nodiscard]] bool resumeAfterSurfaceReplacement() noexcept;

    // Wait for all GPU work to finish. Call before destroying this object
    // or before recreating dependent resources from outside.
    void waitIdle() const;
    [[nodiscard]] VkResult waitIdleChecked() const noexcept;

    // Bounded asynchronous rendered-image readback. Accepted requests complete
    // on a later frame-slot fence, not necessarily physical screen presentation.
    // A rejected request receives no callback. Callbacks must not destroy or
    // re-enter FrameLoop; exceptions are contained. Missing TRANSFER_SRC usage,
    // unsupported formats and XR fail explicitly before readback recording.
    // A zero extent defers the queued request until rendering resumes.
    [[nodiscard]] CaptureAdmission requestCaptureOutcome(CaptureOutcomeFn fn) {
        return m_captures.request(std::move(fn));
    }
    // Compatibility adapter: only successful readbacks invoke the old callback.
    // A busy queue preserves its first request instead of silently replacing it.
    void requestCapture(CaptureFn fn) {
        if (!fn) return;
        const auto admission = requestCaptureOutcome(
            [fn = std::move(fn)](const CaptureOutcome& outcome) {
                if (outcome.status == CaptureStatus::Completed) fn(outcome.image);
                else std::fprintf(stderr, "[FrameLoop] Capture ended (%d): %s\n",
                    int(outcome.status), captureReadbackIssueName(outcome.readbackIssue));
            });
        if (admission != CaptureAdmission::Accepted)
            std::fprintf(stderr, "[FrameLoop] Capture request rejected (%d)\n", int(admission));
    }
    // Explicit callback cancellation before caller-owned objects unwind. This
    // closes capture admission; it neither waits for nor cancels native GPU work.
    void cancelCaptures() noexcept { m_captures.stop(); }

    // Terminal, explicit shutdown outside a frame: close admission, retire GPU
    // work, deliver submitted readbacks, cancel unsubmitted requests. Call while
    // callback owners live. Repeated calls return the original retirement result;
    // no further drawFrame is allowed. Does not report filesystem-writer success.
    [[nodiscard]] VkResult finishCaptures() noexcept;

    std::uint32_t framesInFlight() const noexcept { return m_framesInFlight; }

    // Monotonic graphics-submission evidence used by higher-level resource
    // owners for deferred destruction. A serial is published only after
    // vkQueueSubmit2 succeeds. `completedSubmissionSerial()` advances when
    // the corresponding frame-slot fence is observed signaled or waited
    // successfully; on a single graphics queue that also proves every earlier
    // serial complete.
    [[nodiscard]] std::uint64_t lastSubmittedSerial() const noexcept {
        return m_lastSubmittedSerial;
    }
    [[nodiscard]] std::uint64_t completedSubmissionSerial() const noexcept {
        return m_completedSubmissionSerial;
    }

    enum class SubmissionCompletionPoll : std::uint8_t {
        Complete,
        Pending,
        DeviceLost,
        InvalidSerial,
        Unavailable,
    };

    // Nonblocking completion proof for an accepted graphics submission. This
    // may be called during renderer preparation, before frameActive becomes
    // true. It does not reset fences or retire slot capture/timing data. A
    // terminal/uncertain frame or active recording cannot prove safe owner
    // replacement, even when the requested serial was previously completed.
    [[nodiscard]] SubmissionCompletionPoll pollSubmissionCompletion(
        std::uint64_t serial) noexcept;

    [[nodiscard]] PresentationTransport presentationTransport() const noexcept {
        return m_transport;
    }
    [[nodiscard]] bool usesDesktopWsi() const noexcept {
        return m_transport == PresentationTransport::DesktopWsi;
    }
    [[nodiscard]] bool usesOpenXrCompositor() const noexcept {
        return m_transport == PresentationTransport::OpenXrCompositor;
    }
    [[nodiscard]] Swapchain* desktopSwapchain() noexcept { return m_swap; }
    [[nodiscard]] const Swapchain* desktopSwapchain() const noexcept { return m_swap; }
    [[nodiscard]] XRSwapchain* xrCompositor() noexcept { return m_xrCompositor; }
    [[nodiscard]] const XRSwapchain* xrCompositor() const noexcept { return m_xrCompositor; }

    // Transport-neutral descriptor consumed by presentation-sized resource
    // owners. A non-zero generation means the complete target family is live.
    [[nodiscard]] mgfx::PresentationSurfaceState presentationSurfaceState() const noexcept;
    [[nodiscard]] VkFormat requestedCompositorDepthFormat() const noexcept {
        return m_requestedCompositorDepthFormat;
    }
    void setOpenXrCompositorDepthFormat(VkFormat depthFormat) noexcept;
    [[nodiscard]] VkImageView desktopDepthImageView() const noexcept;

    // These facts reset for each admitted drawFrameOutcome() invocation.
    // Queue acceptance is deliberately separate from visible presentation.
    // A false submit callback with no attempt means the command buffer was not
    // submitted. Once attempted, a false callback leaves acceptance unknown;
    // retain referenced owners until independent completion or teardown.
    [[nodiscard]] bool queueSubmissionAttempted() const noexcept {
        return m_queueSubmissionAttempted;
    }
    [[nodiscard]] bool queueSubmissionAccepted() const noexcept {
        return m_queueSubmissionAccepted;
    }

    // External semaphores are appended to this frame's queue submit. Returns
    // false for a null handle or when the bounded per-frame queue is full;
    // callers can fail their optional interop path without destabilizing the
    // desktop frame. Call only while drawFrame's record callback is active.
    [[nodiscard]] bool enqueueExternalWait(
        VkSemaphore semaphore, VkPipelineStageFlags2 stageMask, std::uint64_t value = 0);
    [[nodiscard]] bool enqueueExternalSignal(
        VkSemaphore semaphore, VkPipelineStageFlags2 stageMask, std::uint64_t value = 0);

    // Fixed callback record for ownership that changes only after queue
    // acceptance. This deliberately avoids std::function: an XR handoff is
    // on the render hot path, where a captured closure could allocate even
    // when FrameLoop's vector capacity is already reserved.
    struct SubmitCommit {
        using Handler = void (*)(void* context, std::uint64_t payload, bool success) noexcept;

        Handler handler = nullptr;
        void* context = nullptr;
        std::uint64_t payload = 0;

        [[nodiscard]] constexpr explicit operator bool() const noexcept {
            return handler != nullptr;
        }
    };
    // Called exactly once before drawFrame exits, including false on recording
    // failure. success means queue acceptance, not GPU completion. Callbacks
    // must not throw or enqueue more work; captured owners must survive the frame.
    // Returns false if the callback is empty or the bounded callback channel
    // is full. Producers that retain native resources must treat false as a
    // recording failure, so FrameLoop can settle already-accepted callbacks.
    [[nodiscard]] bool enqueueSubmitCommit(SubmitCommit commit);

    // Transaction preflight for resource adapters. A producer/consumer that
    // needs several submission-side records can verify all bounded channels
    // before recording any graph-side ownership transition.
    // The frame callback is single-threaded, so capacity cannot change between
    // this check and the immediately following enqueue calls unless the caller
    // itself contributes more submission work.
    [[nodiscard]] bool canEnqueueSubmission(
        FrameSubmissionDemand demand) const noexcept {
        return m_recording
            && m_submissionBudget.acceptsExternal(
                m_externalWaits.size(), demand.externalWaits)
            && m_submissionBudget.acceptsExternal(
                m_externalSignals.size(), demand.externalSignals)
            && m_submissionBudget.acceptsCommit(
                m_submitCommits.size(), demand.commitCallbacks);
    }
    [[nodiscard]] bool canEnqueueExternalSignal() const noexcept {
        return canEnqueueSubmission({.externalSignals = 1U});
    }
    [[nodiscard]] bool canEnqueueSubmitCommit() const noexcept {
        return canEnqueueSubmission({.commitCallbacks = 1U});
    }

    // Compatibility adapter for existing ownership callbacks that naturally
    // capture small value identities. The closure is placed into one of the
    // preallocated fixed-size slots below, so accepting it performs no per-frame
    // heap allocation. If the bounded channel is full, the callback is settled
    // synchronously with success=false instead of silently disappearing.
    template <typename TFn>
        requires (!std::is_same_v<std::remove_cvref_t<TFn>, SubmitCommit>)
    [[nodiscard]] bool enqueueSubmitCommit(TFn&& fn) {
        using Fn = std::decay_t<TFn>;
        static_assert(std::is_invocable_v<Fn&, bool>,
                      "submit commit closure must accept bool");
        static_assert(sizeof(Fn) <= kInlineSubmitCommitBytes,
                      "submit commit closure exceeds inline FrameLoop budget");
        static_assert(alignof(Fn) <= alignof(std::max_align_t),
                      "submit commit closure requires unsupported alignment");
        if (!m_recording)
            throw std::logic_error("Submit callbacks require active frame recording");
        if (!m_submissionBudget.acceptsCommit(m_submitCommits.size())) {
            invokeRejectedSubmitCommit(fn);
            return false;
        }

        InlineSubmitCommitSlot* slot = nullptr;
        for (auto& candidate : m_inlineSubmitCommitSlots) {
            if (!candidate.occupied()) {
                slot = &candidate;
                break;
            }
        }
        if (slot == nullptr) {
            invokeRejectedSubmitCommit(fn);
            return false;
        }
        try {
            slot->template emplace<Fn>(std::forward<TFn>(fn));
        } catch (...) {
            invokeRejectedSubmitCommit(fn);
            return false;
        }
        m_submitCommits.push_back({
            .handler = &resolveInlineSubmitCommit,
            .context = slot,
            .payload = 0U,
        });
        return true;
    }

private:
    static constexpr std::size_t kInlineSubmitCommitBytes = 256U;

    struct InlineSubmitCommitSlot final {
        using Resolver = void (*)(InlineSubmitCommitSlot&, bool) noexcept;

        alignas(std::max_align_t) std::array<std::byte, kInlineSubmitCommitBytes> storage{};
        Resolver resolver = nullptr;

        [[nodiscard]] bool occupied() const noexcept { return resolver != nullptr; }

        template <typename Fn, typename TFn>
        void emplace(TFn&& fn) {
            new (storage.data()) Fn(std::forward<TFn>(fn));
            resolver = [](InlineSubmitCommitSlot& self, bool success) noexcept {
                Fn* callable = std::launder(reinterpret_cast<Fn*>(self.storage.data()));
                try {
                    std::invoke(*callable, success);
                } catch (...) {
                    // Ownership settlement callbacks are noexcept by contract.
                    // Contain legacy exceptions so FrameLoop can finish settling
                    // the remaining bounded callbacks deterministically.
                }
                callable->~Fn();
                self.resolver = nullptr;
            };
        }

        void resolve(bool success) noexcept {
            if (resolver) resolver(*this, success);
        }
    };

    template <typename TFn>
    static void invokeRejectedSubmitCommit(TFn& fn) noexcept {
        try {
            std::invoke(fn, false);
        } catch (...) {
        }
    }

    static void resolveInlineSubmitCommit(
        void* context, std::uint64_t, bool success) noexcept {
        if (context != nullptr)
            static_cast<InlineSubmitCommitSlot*>(context)->resolve(success);
    }
    using RecordInvokeFn = void (*)(const void*, const FrameContext&);
    [[nodiscard]] FrameOutcome drawFrameOutcomeErased(
        const void* recordObject, RecordInvokeFn invoke);
    [[nodiscard]] FrameOutcome drawFrameOutcomeErased(
        const void* recordObject, RecordInvokeFn invoke, Preparation preparation);

    void initializeCadence(const CreateInfo& info);
    void resolveSubmitCommits(bool success) noexcept;
    void allocatePerFrameResources();
    void destroyPerFrameResources() noexcept;
    void initializeGpuTiming(bool requested);
    [[nodiscard]] VkResult collectGpuTiming(std::uint32_t slot) noexcept;
    // Rebuild the per-swapchain-image renderDone semaphores after a swapchain
    // recreate: imageCount can change, and these are indexed by image index.
    void rebuildRenderDoneSemaphores(bool queueSubmissionAccepted = false);
    [[nodiscard]] bool renderDoneSemaphoresMatchSwapchain() const noexcept;
    void pollCompletedSubmissionSerials();
    void collectCompletedCaptures();
    [[nodiscard]] bool tryRecreateSwapchain(bool queueSubmissionAccepted = false);
    [[nodiscard]] VkResult retireFrameSubmissionsForSwapchainRecreation() noexcept;
    void latchPresentationFault(PresentationFaultKind kind,
                                PresentationFaultStage stage,
                                VkResult result,
                                bool queueSubmissionAccepted = false) noexcept;
    [[nodiscard]] std::optional<FrameOutcome> requiredRecoveryOutcome() const noexcept;

    void recordTransition(VkCommandBuffer cmd, VkImage img,
                          VkImageLayout oldL, VkImageLayout newL,
                          VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                          VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                          VkImageAspectFlags aspect,
                          std::uint32_t baseArrayLayer = 0,
                          std::uint32_t layerCount = 1);

    Context*   m_ctx  = nullptr;
    Swapchain* m_swap = nullptr;
    XRSwapchain* m_xrCompositor = nullptr;
    PresentationTransport m_transport = PresentationTransport::DesktopWsi;
    VkFormat m_compositorDepthFormat = VK_FORMAT_D32_SFLOAT;

    std::uint32_t m_framesInFlight = 2;
    std::uint32_t m_currentFrame   = 0;
    FrameSubmissionBudget m_submissionBudget{};
    VkPipelineStageFlags2 m_desktopAcquireWaitStageMask =
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkCommandPool m_cmdPool = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> m_cmdBuffers;
    std::vector<VkSemaphore>     m_imageReadySemaphores;
    std::vector<VkSemaphore>     m_renderDoneSemaphores;
    std::uint64_t                m_renderDoneSwapchainGeneration = 0;
    std::vector<VkFence>         m_inFlightFences;
    std::vector<std::uint64_t>   m_frameSlotSubmissionSerials;
    std::uint64_t                m_lastSubmittedSerial = 0;
    std::uint64_t                m_completedSubmissionSerial = 0;
    std::vector<VkSemaphoreSubmitInfo> m_externalWaits;
    std::vector<VkSemaphoreSubmitInfo> m_externalSignals;
    // Reused assembly buffers for vkQueueSubmit2. They retain capacity across
    // frames so the ordinary no-external-semaphore path performs no heap work.
    std::vector<VkSemaphoreSubmitInfo> m_submitWaitInfos;
    std::vector<VkSemaphoreSubmitInfo> m_submitSignalInfos;
    std::vector<SubmitCommit> m_submitCommits;
    std::vector<InlineSubmitCommitSlot> m_inlineSubmitCommitSlots;
    bool m_attemptActive = false; // includes admission/preparation before cadence
    bool m_frameActive = false;
    bool m_recording = false;
    bool m_queueSubmissionAttempted = false;
    bool m_queueSubmissionAccepted = false;
    bool m_frameFailed = false;
    bool m_swapchainRecreationPending = false;
    PresentationFault m_presentationFault{};
    FrameTimingSample m_lastTimingSample{};
    VkQueryPool m_gpuQueryPool = VK_NULL_HANDLE;
    // Native-device dispatch avoids linking API-29 Android against a 1.3 export
    // and cannot retain a function from a previous presentation island.
    PFN_vkCmdWriteTimestamp2 m_writeTimestamp = nullptr;
    GpuTimingStatus m_gpuTimingStatus = GpuTimingStatus::Disabled;
    GpuTimestampCapabilities m_gpuTimestampCapabilities{};
    std::vector<GpuTimingSlot> m_gpuTimingSlots;
    std::uint64_t m_gpuSubmission = 0;
    std::uint64_t m_gpuRendererId = 0;
    std::uint32_t m_gpuCurrentFrameStageMask = 0;
    GpuRenderCoverage m_gpuCurrentFrameRenderCoverage{};
    GpuImageFormation m_gpuCurrentFrameImageFormation{};
    GpuSyntheticViewRecipe m_gpuCurrentFrameSyntheticView{};
    GpuFramePassSelection m_gpuCurrentFramePassSelection{};
    GpuGuideDrawRecording m_gpuCurrentFrameGuideDrawRecording{};
    DigitalPanelFrameSample m_captureCurrentFrameDigitalPanels{};
    EmissionFrameSample m_captureCurrentFrameEmission{};
    CapturedViewInputs m_captureCurrentFrameViewInputs{};

    double m_lastFrameTimeSec  = 0.0;
    double m_firstFrameTimeSec = 0.0;
    bool   m_haveFirstFrame    = false;

    CaptureLifecycle m_captures;
    std::vector<std::unique_ptr<Buffer>> m_captureBuffers;  // lazily sized host-visible staging
    VkFormat m_requestedCompositorDepthFormat = VK_FORMAT_D32_SFLOAT;
};

}  // namespace mgfx::vk
