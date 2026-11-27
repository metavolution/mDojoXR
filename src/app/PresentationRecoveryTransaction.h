#pragma once

// PresentationRecoveryTransaction — Host-neutral bounded state machine for
// presentation-island reconstruction (`DesktopPresentationRecovery` and
// `QuestPresentationRecovery`).
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Both Desktop WSI and Quest OpenXR isolate GPU/compositor lifetime inside a
// replaceable "presentation island" while keeping canonical tracking, gameplay
// authority, and session recordings outside that island.
//
// When a fatal device or session fault occurs, both hosts execute the exact
// same bounded recovery protocol:
//   1. Admission (`canAcceptReceipt` / `hasReconstructionBudget`):
//      Reject duplicate/stale receipts and cap total reconstruction attempts at
//      `kMaxReconstructionAttempts` (3) with monotonic `deviceGeneration` ids.
//   2. Recipe Freezing (`freezeCandidate` / `armPending`):
//      Snapshot the *currently effective* presentation recipe (including any
//      live runtime quality switches) into transaction-owned heap storage so
//      destroying the failed runtime never destroys the retry blueprint.
//   3. Bounded Candidate Retry (`beginAttempt` -> `commitReplacement` /
//      `deferRetry` / `abort`):
//      Construct a complete replacement candidate off to the side; publish only
//      on full success, defer transient failures with `kRetryBackoff` (100 ms),
//      and release frozen state immediately on permanent failure or budget
//      exhaustion.
//
// Host-specific mechanics—such as Desktop swapchain surface replacement or
// Quest `RebindableXRTrackingSource` unbind/rebind ordering—stay explicit in
// their respective host adapters.
// ───────────────────────────────────────────────────────────────────────────

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>

#include "app/PresentationFrameReceipt.h"

namespace mdojo {

template <typename Recipe>
class PresentationRecoveryTransaction {
public:
    static constexpr std::uint32_t kMaxReconstructionAttempts = 3;
    static constexpr std::chrono::milliseconds kRetryBackoff{100};

    PresentationRecoveryTransaction() = default;
    ~PresentationRecoveryTransaction() = default;

    PresentationRecoveryTransaction(const PresentationRecoveryTransaction&) = delete;
    PresentationRecoveryTransaction& operator=(const PresentationRecoveryTransaction&) = delete;
    PresentationRecoveryTransaction(PresentationRecoveryTransaction&&) = delete;
    PresentationRecoveryTransaction& operator=(PresentationRecoveryTransaction&&) = delete;

    [[nodiscard]] bool pending() const noexcept { return m_pending; }
    [[nodiscard]] std::uint32_t attempts() const noexcept { return m_attempts; }
    [[nodiscard]] std::uint32_t deviceReplacements() const noexcept {
        return m_deviceReplacements;
    }
    [[nodiscard]] std::uint64_t nextDeviceGeneration() const noexcept {
        return m_nextDeviceGeneration;
    }
    [[nodiscard]] const FrameReceipt& trigger() const noexcept { return m_trigger; }

    [[nodiscard]] bool retryReady() const noexcept {
        return !m_pending || std::chrono::steady_clock::now() >= m_retryNotBefore;
    }

    [[nodiscard]] PresentationGeneration candidateGeneration() const noexcept {
        return {m_nextDeviceGeneration, 0, 0};
    }

    [[nodiscard]] bool canAcceptReceipt(
        const FrameReceipt& receipt,
        std::uint64_t activeDeviceGeneration) const noexcept {
        return !m_pending && receipt.endGeneration.device == activeDeviceGeneration;
    }

    [[nodiscard]] bool hasReconstructionBudget(
        std::uint64_t activeDeviceGeneration) const noexcept {
        return m_attempts < kMaxReconstructionAttempts &&
               activeDeviceGeneration != std::numeric_limits<std::uint64_t>::max();
    }

    void recordTrigger(const FrameReceipt& receipt) noexcept { m_trigger = receipt; }

    void freezeCandidate(const Recipe& activeRecipe) {
        m_candidateRecipe = std::make_unique<Recipe>(activeRecipe);
    }

    void clearFrozenCandidate() noexcept { m_candidateRecipe.reset(); }

    void armPendingFromFrozen(std::uint64_t activeDeviceGeneration) noexcept {
        m_nextDeviceGeneration = activeDeviceGeneration + 1;
        m_retryNotBefore = {};
        m_pending = true;
    }

    void armPending(const FrameReceipt& receipt,
                    const Recipe& activeRecipe,
                    std::uint64_t activeDeviceGeneration) {
        m_trigger = receipt;
        m_candidateRecipe = std::make_unique<Recipe>(activeRecipe);
        armPendingFromFrozen(activeDeviceGeneration);
    }

    [[nodiscard]] bool hasValidPendingCandidate() const noexcept {
        return m_pending && m_nextDeviceGeneration != 0 &&
               m_attempts < kMaxReconstructionAttempts &&
               static_cast<bool>(m_candidateRecipe);
    }

    [[nodiscard]] const Recipe& candidateRecipe() const noexcept {
        return *m_candidateRecipe;
    }

    void beginAttempt() noexcept { ++m_attempts; }

    void commitReplacement() noexcept {
        m_pending = false;
        m_retryNotBefore = {};
        m_candidateRecipe.reset();
        ++m_deviceReplacements;
    }

    // Returns true when another retry remains within budget, or false after
    // aborting the transaction and releasing the frozen candidate recipe.
    [[nodiscard]] bool deferOrAbort(bool mayRetry, bool useBackoff) noexcept {
        if (mayRetry && m_attempts < kMaxReconstructionAttempts) {
            if (useBackoff) {
                m_retryNotBefore = std::chrono::steady_clock::now() + kRetryBackoff;
            }
            return true;
        }
        abort();
        return false;
    }

    void abort() noexcept {
        m_pending = false;
        m_retryNotBefore = {};
        m_candidateRecipe.reset();
    }

private:
    bool m_pending = false;
    std::uint32_t m_attempts = 0;
    std::uint32_t m_deviceReplacements = 0;
    std::uint64_t m_nextDeviceGeneration = 0;
    std::chrono::steady_clock::time_point m_retryNotBefore{};
    std::unique_ptr<Recipe> m_candidateRecipe;
    FrameReceipt m_trigger{};
};

}  // namespace mdojo
