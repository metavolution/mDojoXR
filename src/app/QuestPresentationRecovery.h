#pragma once

// Bounded whole-island recovery for the standalone Quest presentation host.
//
// A recovery transaction owns only presentation reconstruction policy. Durable
// tracking/session state remains outside the island. Admission happens only
// after the already-completed session step has resolved normal termination;
// reconstruction is deferred to the next host boundary so the triggering
// QuestFrameScope has already closed its xrBeginFrame/xrEndFrame obligation.

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

#include "app/PresentationFrameReceipt.h"
#include "app/PresentationRecoveryDiagnostic.h"
#include "app/PresentationRecoveryTransaction.h"
#include "mgfx/vk/XRFrameReceipt.h"

namespace mdojo {

class QuestPresentationRuntime;
struct QuestPresentationRecipe;
class RebindableXRTrackingSource;

enum class QuestRecoveryProgress : std::uint8_t {
    None,
    ReconstructionPending,
    DeviceReconstructed,
    RetryDeferred,
    Failed,
};

struct QuestRecoveryResult {
    QuestRecoveryProgress progress = QuestRecoveryProgress::None;
    VkResult result = VK_SUCCESS;
    PresentationGeneration generation{};
    PresentationRecoveryDiagnostic detail;
    // Exact native construction failure, when available. Never encode XrResult
    // as VkResult: result above retains its existing recovery-policy meaning.
    std::optional<std::int32_t> xrResult{};
};

class QuestPresentationRecovery {
public:
    QuestPresentationRecovery(void* androidVm,
                              void* androidActivity,
                              RebindableXRTrackingSource& trackingBinding) noexcept;
    ~QuestPresentationRecovery();

    QuestPresentationRecovery(const QuestPresentationRecovery&) = delete;
    QuestPresentationRecovery& operator=(const QuestPresentationRecovery&) = delete;
    QuestPresentationRecovery(QuestPresentationRecovery&&) = delete;
    QuestPresentationRecovery& operator=(QuestPresentationRecovery&&) = delete;

    static constexpr std::uint32_t kMaxReconstructionAttempts =
        PresentationRecoveryTransaction<QuestPresentationRecipe>::kMaxReconstructionAttempts;
    static constexpr std::chrono::milliseconds kRetryBackoff =
        PresentationRecoveryTransaction<QuestPresentationRecipe>::kRetryBackoff;

    [[nodiscard]] bool pending() const noexcept { return m_transaction.pending(); }
    [[nodiscard]] bool retryReady() const noexcept;
    [[nodiscard]] std::uint32_t attempts() const noexcept { return m_transaction.attempts(); }
    [[nodiscard]] std::uint32_t deviceReplacements() const noexcept {
        return m_transaction.deviceReplacements();
    }
    [[nodiscard]] const FrameReceipt& trigger() const noexcept { return m_transaction.trigger(); }

    // Freeze the effective recipe and next device generation without changing
    // lifetime yet. The triggering QuestFrameScope still exists at this call
    // site and must be allowed to close normally before the island is retired.
    [[nodiscard]] QuestRecoveryResult begin(
        const FrameReceipt& receipt,
        const QuestPresentationRuntime& presentation,
        std::optional<mgfx::vk::XRFrameReceipt> xrFailure = std::nullopt);

    // At a later host boundary, unbind canonical tracking from the old native
    // source before destroying it, retire/reset the complete graphics-backed
    // XrSession island, construct a coherent replacement candidate, then bind
    // tracking to that candidate atomically. A failed candidate leaves tracking
    // unbound. Known permanent capability/contract failures end recovery;
    // other failures retry from the frozen recipe within the bounded budget.
    [[nodiscard]] QuestRecoveryResult reconstruct(
        std::unique_ptr<QuestPresentationRuntime>& presentation);

private:
    void* m_androidVm = nullptr;
    void* m_androidActivity = nullptr;
    RebindableXRTrackingSource& m_trackingBinding;

    bool m_oldIslandRetired = false;
    PresentationRecoveryTransaction<QuestPresentationRecipe> m_transaction;
    // Preserve the last candidate's native XR result across backoff receipts.
    std::optional<std::int32_t> m_retryXRResult{};
};

}  // namespace mdojo
