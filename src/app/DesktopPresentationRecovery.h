#pragma once

// Host-owned recovery policy for the replaceable desktop Vulkan island. It
// copies diagnostic facts but does not own a device, tracking state, gameplay,
// or session termination policy.

#include <chrono>
#include <cstdint>
#include <memory>

#include "app/PresentationFrameReceipt.h"
#include "app/PresentationRecoveryDiagnostic.h"
#include "app/PresentationRecoveryTransaction.h"

namespace mgfx::vk { class Window; }

namespace mdojo {

class DesktopPresentationRuntime;
struct DesktopPresentationRecipe;

enum class DesktopRecoveryProgress : std::uint8_t {
    None,
    SurfaceReplaced,
    ReconstructionPending,
    DeviceReconstructed,
    RetryDeferred,
    Failed,
};

struct DesktopRecoveryResult {
    DesktopRecoveryProgress progress = DesktopRecoveryProgress::None;
    VkResult result = VK_SUCCESS;
    PresentationGeneration generation{};
    PresentationRecoveryDiagnostic detail;
};

class DesktopPresentationRecovery {
public:
    DesktopPresentationRecovery() = default;
    ~DesktopPresentationRecovery();
    DesktopPresentationRecovery(const DesktopPresentationRecovery&) = delete;
    DesktopPresentationRecovery& operator=(const DesktopPresentationRecovery&) = delete;
    DesktopPresentationRecovery(DesktopPresentationRecovery&&) = delete;
    DesktopPresentationRecovery& operator=(DesktopPresentationRecovery&&) = delete;

    static constexpr std::uint32_t kMaxReconstructionAttempts =
        PresentationRecoveryTransaction<DesktopPresentationRecipe>::kMaxReconstructionAttempts;
    static constexpr std::chrono::milliseconds kRetryBackoff =
        PresentationRecoveryTransaction<DesktopPresentationRecipe>::kRetryBackoff;

    [[nodiscard]] bool pending() const noexcept { return m_transaction.pending(); }
    [[nodiscard]] std::uint32_t attempts() const noexcept { return m_transaction.attempts(); }
    [[nodiscard]] std::uint32_t deviceReplacements() const noexcept {
        return m_transaction.deviceReplacements();
    }
    [[nodiscard]] std::uint32_t surfaceReplacements() const noexcept { return m_surfaceReplacements; }
    [[nodiscard]] const FrameReceipt& trigger() const noexcept { return m_transaction.trigger(); }

    // Begin recovery from one already-observed renderer fault. This is a
    // mutating ownership boundary and must therefore be called only after the
    // completed durable step has resolved normal termination. Surface loss is
    // repaired locally; device loss retires the island and schedules a later
    // complete candidate construction.
    [[nodiscard]] DesktopRecoveryResult begin(
        const FrameReceipt& receipt, DesktopPresentationRuntime& desktop);

    // Destroy the retired island before constructing a candidate against the
    // durable native window. The transaction-owned frozen recipe survives a failed
    // candidate, so RetryDeferred performs a real later retry without borrowing the
    // destroyed runtime. Publication occurs only after full construction.
    [[nodiscard]] DesktopRecoveryResult reconstruct(
        std::unique_ptr<DesktopPresentationRuntime>& desktop,
        mgfx::vk::Window& hostWindow);

private:
    std::uint32_t m_surfaceReplacements = 0;
    PresentationRecoveryTransaction<DesktopPresentationRecipe> m_transaction;
};

}  // namespace mdojo
