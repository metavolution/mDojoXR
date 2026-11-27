#include "app/DesktopPresentationRecovery.h"

#include <exception>
#include <limits>
#include <utility>

#include "app/DesktopPresentationRuntime.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameOutcome.h"
#include "mgfx/vk/Window.h"

namespace mdojo {

DesktopPresentationRecovery::~DesktopPresentationRecovery() = default;

DesktopRecoveryResult DesktopPresentationRecovery::begin(
    const FrameReceipt& receipt, DesktopPresentationRuntime& desktop) {
    if (!mgfx::vk::frameOutcomeRequiresHostRecovery(receipt.outcome)) return {};
    if (!m_transaction.canAcceptReceipt(receipt, desktop.generation().device)) {
        return {DesktopRecoveryProgress::Failed, VK_ERROR_INITIALIZATION_FAILED,
                desktop.generation(), "stale or repeated desktop recovery receipt"};
    }

    m_transaction.recordTrigger(receipt);  // preserve native fault before surface recovery clears it
    if (mgfx::vk::frameOutcomeRequiresSurfaceReplacement(receipt.outcome)) {
        const SurfaceRecoveryResult surface = desktop.recoverSurface();
        if (surface.disposition == SurfaceRecoveryDisposition::Resumed) {
            if (m_surfaceReplacements != std::numeric_limits<std::uint32_t>::max()) {
                ++m_surfaceReplacements;
            }
            return {DesktopRecoveryProgress::SurfaceReplaced, VK_SUCCESS,
                    desktop.generation(), {}};
        }
        if (surface.disposition == SurfaceRecoveryDisposition::Failed) {
            return {DesktopRecoveryProgress::Failed, surface.result,
                    desktop.generation(), "surface replacement failed"};
        }
    }

    // Freeze the *current* effective recipe before retiring the failed
    // runtime. Quality switches may have changed it since startup, and retry
    // attempts must not depend on the lifetime of the old device island.
    m_transaction.freezeCandidate(desktop.recipe());
    const VkResult retirement = desktop.retire();
    if (retirement != VK_SUCCESS && retirement != VK_ERROR_DEVICE_LOST) {
        m_transaction.clearFrozenCandidate();
        return {DesktopRecoveryProgress::Failed, retirement,
                desktop.generation(), "presentation-island retirement failed"};
    }
    if (!m_transaction.hasReconstructionBudget(desktop.generation().device)) {
        m_transaction.clearFrozenCandidate();
        return {DesktopRecoveryProgress::Failed, receipt.fault.result,
                desktop.generation(), "desktop reconstruction budget exhausted"};
    }
    m_transaction.armPendingFromFrozen(desktop.generation().device);
    return {DesktopRecoveryProgress::ReconstructionPending, receipt.fault.result,
             desktop.generation(), {}};
}

DesktopRecoveryResult DesktopPresentationRecovery::reconstruct(
    std::unique_ptr<DesktopPresentationRuntime>& desktop,
    mgfx::vk::Window& hostWindow) {
    if (!m_transaction.pending()) return {};
    const PresentationGeneration candidateGeneration = m_transaction.candidateGeneration();
    if (!m_transaction.hasValidPendingCandidate() || (desktop && !desktop->retired())) {
        m_transaction.abort();
        return {DesktopRecoveryProgress::Failed, VK_ERROR_INITIALIZATION_FAILED,
                candidateGeneration, "invalid desktop reconstruction state"};
    }

    // The old runtime is destroyed at most once. RetryDeferred may therefore
    // enter here with a null desktop pointer; the recovery transaction owns the
    // frozen effective recipe and can construct another candidate independently.
    desktop.reset();
    m_transaction.beginAttempt();
    try {
        auto candidate = std::make_unique<DesktopPresentationRuntime>(
            hostWindow,
            m_transaction.candidateRecipe(),
            m_transaction.nextDeviceGeneration());
        desktop = std::move(candidate);
        m_transaction.commitReplacement();
        return {DesktopRecoveryProgress::DeviceReconstructed, VK_SUCCESS,
                desktop->generation(), {}};
    } catch (const mgfx::vk::VulkanError& error) {
        if (m_transaction.deferOrAbort(/*mayRetry=*/true, /*useBackoff=*/false)) {
            return {DesktopRecoveryProgress::RetryDeferred, error.result(),
                    candidateGeneration, error.what()};
        }
        return {DesktopRecoveryProgress::Failed, error.result(),
                candidateGeneration, error.what()};
    } catch (const std::exception& error) {
        m_transaction.abort();
        return {DesktopRecoveryProgress::Failed, VK_ERROR_INITIALIZATION_FAILED,
                candidateGeneration, error.what()};
    }
}

}  // namespace mdojo
