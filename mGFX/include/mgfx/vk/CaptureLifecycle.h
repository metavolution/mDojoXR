#pragma once

#include "mgfx/DigitalPanelFrameSample.h"
#include "mgfx/EmissionFrameSample.h"
#include "mgfx/vk/CaptureEligibility.h"
#include "mgfx/vk/CapturedViewInputs.h"
#include "mgfx/vk/FrameGpuTiming.h"
#include <vulkan/vulkan_core.h>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mgfx::vk {

// Pixels belong to FrameLoop's staging buffer and are valid only in the callback.
struct CaptureResult {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    const std::uint8_t* pixels = nullptr;
};
using CaptureFn = std::function<void(const CaptureResult&)>;

enum class CaptureAdmission { Accepted, Busy, Closed, Invalid };
enum class CaptureStatus { Completed, Failed, Cancelled };
struct CaptureOutcome {
    CaptureStatus status = CaptureStatus::Failed;
    // Failure/cancellation does not cancel submitted GPU work or retire storage.
    bool submitted = false;
    CaptureResult image{};
    CaptureReadbackIssue readbackIssue = CaptureReadbackIssue::None;
    // Exact graphics submission that recorded the readback copy. Zero means
    // the request never crossed queue acceptance. This is observation
    // provenance only; it does not own or retire the submission.
    std::uint64_t submissionSerial = 0U;
    // Copy from this readback's recording, never from the frame delivering it.
    GpuTimingWorkload workload{};
    // Only successful submitted readback exposes this frame-local receipt.
    DigitalPanelFrameSample digitalPanels{};
    EmissionFrameSample emission{};
    CapturedViewInputs viewInputs{};
};
using CaptureOutcomeFn = std::function<void(const CaptureOutcome&)>;

// Callback ownership only. FrameLoop alone owns buffers, native submission and
// completion evidence. No destructor callbacks: captured owners may be gone.
class CaptureLifecycle {
public:
    explicit CaptureLifecycle(std::size_t slots) : slots_(slots) {}
    CaptureLifecycle(const CaptureLifecycle&) = delete;
    CaptureLifecycle& operator=(const CaptureLifecycle&) = delete;

    [[nodiscard]] CaptureAdmission request(CaptureOutcomeFn fn) {
        if (!fn) return CaptureAdmission::Invalid;
        if (closed_) return CaptureAdmission::Closed;
        if (delivering_ || queued_) return CaptureAdmission::Busy;
        queued_ = std::move(fn);
        return CaptureAdmission::Accepted;
    }

    [[nodiscard]] bool queued() const noexcept { return bool(queued_); }
    [[nodiscard]] bool retirementStarted() const noexcept { return retirementStarted_; }
    [[nodiscard]] bool submitted(std::size_t slot) const noexcept {
        return slots_[slot].stage == Stage::Submitted;
    }

    // The production allocation/copy gate. An unsupported request fails alone:
    // other submitted slots and future capture admission remain intact.
    [[nodiscard]] VkDeviceSize prepareReadback(std::size_t slot, CaptureResult image,
        VkImageUsageFlags usage, bool xr, const GpuTimingWorkload& workload = {}) {
        return prepareReadback(slot,image,usage,xr,workload,{});
    }
    [[nodiscard]] VkDeviceSize prepareReadback(std::size_t slot, CaptureResult image,
        VkImageUsageFlags usage, bool xr, const GpuTimingWorkload& workload,
        const DigitalPanelFrameSample& digitalPanels, const EmissionFrameSample& emission = {},
        const CapturedViewInputs& viewInputs = {}) {
        if (!queued_) return 0;
        if (viewInputs.known && !viewInputs.valid()) return 0;
        const auto eligible = captureEligibility({image.width, image.height}, image.format, usage, xr);
        if (eligible.issue == CaptureReadbackIssue::ZeroExtent) return 0;
        if (eligible.issue != CaptureReadbackIssue::None) {
            auto fn = std::move(queued_);
            image.pixels = nullptr;
            invoke(std::move(fn), {CaptureStatus::Failed, false, image, eligible.issue});
            return 0;
        }
        if (!beginRecording(slot, image, workload, digitalPanels, emission, viewInputs))
            throw std::logic_error("capture slot was not retired before recording");
        return eligible.bytes;
    }

    bool beginRecording(std::size_t slot, CaptureResult image,
                        const GpuTimingWorkload& workload = {}) noexcept {
        return beginRecording(slot,image,workload,{});
    }
    bool beginRecording(std::size_t slot, CaptureResult image,
                        const GpuTimingWorkload& workload,
                        const DigitalPanelFrameSample& digitalPanels, const EmissionFrameSample& emission = {},
                        const CapturedViewInputs& viewInputs = {}) noexcept {
        auto& pending = slots_[slot];
        if (!queued_ || pending.stage != Stage::Empty || !(digitalPanels.empty() || digitalPanels.valid()) ||
            !(emission.empty() || emission.valid()) || (viewInputs.known && !viewInputs.valid()) ||
            (digitalPanels.valid() && emission.valid() &&
             std::bit_cast<std::uint64_t>(digitalPanels.logicalSeconds)!=std::bit_cast<std::uint64_t>(emission.logicalSeconds))) return false;
        image.pixels = nullptr;
        pending.image = image;
        pending.workload = workload;
        pending.digitalPanels = digitalPanels;
        pending.emission = emission;
        pending.viewInputs = viewInputs.known ? viewInputs : CapturedViewInputs{};
        pending.fn = std::move(queued_);
        pending.stage = Stage::Recorded;
        return true;
    }

    // A recorded request whose optional staging allocation failed has never
    // reached the GPU. Settle it once without closing admission or touching
    // other submitted slots. Its prior slot buffer remains FrameLoop-owned.
    [[nodiscard]] bool failRecordedAllocation(std::size_t slot) noexcept {
        auto& pending = slots_[slot];
        if (pending.stage != Stage::Recorded) return false;
        CaptureOutcome outcome{CaptureStatus::Failed, false, pending.image,
                               CaptureReadbackIssue::AllocationFailed};
        outcome.workload = pending.workload;
        auto fn = std::move(pending.fn);
        pending = {};
        invoke(std::move(fn), outcome);
        return true;
    }

    void markSubmitted(std::size_t slot, std::uint64_t submissionSerial = 0U) noexcept {
        auto& pending = slots_[slot];
        if (pending.stage != Stage::Recorded) return;
        pending.submissionSerial = submissionSerial;
        pending.stage = Stage::Submitted;
    }

    // Call only after successful fence/retirement evidence. A recorded command
    // or successful presentation alone is not evidence of a completed readback.
    void complete(std::size_t slot, const std::uint8_t* pixels) noexcept {
        auto& pending = slots_[slot];
        if (pending.stage != Stage::Submitted || delivering_) return;
        CaptureOutcome outcome{pixels ? CaptureStatus::Completed : CaptureStatus::Failed,
                               true, pending.image};
        outcome.submissionSerial = pending.submissionSerial;
        outcome.workload = pending.workload;
        if (pixels) {
            outcome.digitalPanels = pending.digitalPanels;
            outcome.emission = pending.emission;
            outcome.viewInputs = pending.viewInputs;
        }
        outcome.image.pixels = pixels;
        auto fn = std::move(pending.fn);
        pending = {};
        invoke(std::move(fn), outcome);
    }

    // Explicit finalization while callback owners and buffers still exist.
    // Wait/reader are injected so the exact production ordering is device-free
    // testable. Only FrameLoop supplies native completion evidence and pixels.
    template<class Wait, class ReadPixels>
    VkResult finishAfterRetirement(Wait&& wait, ReadPixels&& readPixels) noexcept {
        if (delivering_) return VK_NOT_READY;
        if (retirementStarted_) return retirementResult_;
        closed_ = true;
        retirementStarted_ = true;
        try { retirementResult_ = std::forward<Wait>(wait)(); }
        catch (...) { retirementResult_ = VK_ERROR_UNKNOWN; }
        if (retirementResult_ != VK_SUCCESS) {
            stop(CaptureStatus::Failed);
            return retirementResult_;
        }
        for (std::size_t slot = 0; slot < slots_.size(); ++slot) {
            if (!submitted(slot)) continue;
            const std::uint8_t* pixels = nullptr;
            try { pixels = readPixels(slot); }
            catch (...) { /* Completed GPU work with unavailable host pixels. */ }
            complete(slot, pixels);
        }
        // Queued/recorded captures never reached the GPU; do not invent pixels
        // or render another frame to fulfill them during shutdown.
        stop(CaptureStatus::Cancelled);
        return retirementResult_;
    }

    // Must be called explicitly while callback owners are alive. Closing
    // admission first prevents callbacks from refilling the queue during cleanup.
    void stop(CaptureStatus reason = CaptureStatus::Cancelled) noexcept {
        closed_ = true;
        if (reason == CaptureStatus::Completed) reason = CaptureStatus::Cancelled;
        auto queued = std::move(queued_);
        invoke(std::move(queued), {reason, false, {}});
        for (auto& pending : slots_) {
            CaptureOutcome outcome{reason, pending.stage == Stage::Submitted, pending.image};
            outcome.submissionSerial = pending.stage == Stage::Submitted
                ? pending.submissionSerial : 0U;
            outcome.workload = pending.workload;
            auto fn = std::move(pending.fn);
            pending = {};
            invoke(std::move(fn), outcome);
        }
    }

private:
    enum class Stage { Empty, Recorded, Submitted };
    struct Pending {
        CaptureOutcomeFn fn;
        CaptureResult image{};
        std::uint64_t submissionSerial = 0U;
        GpuTimingWorkload workload{};
        DigitalPanelFrameSample digitalPanels{};
        EmissionFrameSample emission{};
        CapturedViewInputs viewInputs{};
        Stage stage = Stage::Empty;
    };
    void invoke(CaptureOutcomeFn fn, const CaptureOutcome& outcome) noexcept {
        if (!fn) return;
        const bool wasDelivering = std::exchange(delivering_, true);
        try { fn(outcome); }
        catch (...) { std::fprintf(stderr, "[FrameLoop] Capture callback threw\n"); }
        delivering_ = wasDelivering;
    }
    std::vector<Pending> slots_;
    CaptureOutcomeFn queued_;
    bool closed_ = false;
    bool delivering_ = false;
    bool retirementStarted_ = false;
    VkResult retirementResult_ = VK_NOT_READY;
};

} // namespace mgfx::vk
