#include "app/QuestPresentationRecovery.h"

#include <exception>
#include <limits>
#include <stdexcept>
#include <utility>

#include "app/QuestPresentationRuntime.h"
#include "app/QuestRecoveryRetryPolicy.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameOutcome.h"
#include "mgfx/vk/XRContext.h"
#include "mgfx/vk/XRError.h"
#include "xr/RebindableXRTrackingSource.h"

namespace mdojo {

QuestPresentationRecovery::QuestPresentationRecovery(
    void* androidVm,
    void* androidActivity,
    RebindableXRTrackingSource& trackingBinding) noexcept
    : m_androidVm(androidVm),
      m_androidActivity(androidActivity),
      m_trackingBinding(trackingBinding) {}

QuestPresentationRecovery::~QuestPresentationRecovery() = default;

bool QuestPresentationRecovery::retryReady() const noexcept {
    return m_transaction.retryReady();
}

QuestRecoveryResult QuestPresentationRecovery::begin(
    const FrameReceipt& receipt,
    const QuestPresentationRuntime& presentation,
    std::optional<mgfx::vk::XRFrameReceipt> xrFailure) {
    const bool imageWaitTimeout = xrFailure && questImageWaitNeedsReconstruction(*xrFailure) &&
        !receipt.queueSubmissionAccepted;
    if (!mgfx::vk::frameOutcomeRequiresHostRecovery(receipt.outcome) && !imageWaitTimeout) return {};

    if (!m_transaction.canAcceptReceipt(receipt, presentation.generation().device)) {
        return {
            QuestRecoveryProgress::Failed,
            VK_ERROR_INITIALIZATION_FAILED,
            presentation.generation(),
            "stale or repeated Quest recovery receipt",
        };
    }

    if (!m_transaction.hasReconstructionBudget(presentation.generation().device)) {
        return {
            QuestRecoveryProgress::Failed,
            receipt.fault.result,
            presentation.generation(),
            "Quest reconstruction budget exhausted",
        };
    }

    // Freeze current effective product/quality state. A live X/Y quality
    // transition may have changed the recipe since startup; recovery must
    // rebuild what the player was actually using, not replay launch defaults.
    m_transaction.armPending(
        receipt, presentation.recipe(), presentation.generation().device);
    m_oldIslandRetired = false;
    m_retryXRResult =
        imageWaitTimeout ? std::optional<std::int32_t>(xrFailure->nativeResult) : std::nullopt;

    return {
        QuestRecoveryProgress::ReconstructionPending,
        receipt.fault.result,
        presentation.generation(),
        {},
        m_retryXRResult,
    };
}

QuestRecoveryResult QuestPresentationRecovery::reconstruct(
    std::unique_ptr<QuestPresentationRuntime>& presentation) {
    if (!m_transaction.pending()) return {};

    const PresentationGeneration candidateGeneration =
        m_transaction.candidateGeneration();
    if (!m_transaction.hasValidPendingCandidate()) {
        m_transaction.abort();
        return {
            QuestRecoveryProgress::Failed,
            VK_ERROR_INITIALIZATION_FAILED,
            candidateGeneration,
            "invalid Quest reconstruction state",
        };
    }

    if (!retryReady()) {
        return {
            QuestRecoveryProgress::RetryDeferred,
            m_transaction.trigger().fault.result,
            candidateGeneration,
            "Quest reconstruction backoff",
            m_retryXRResult,
        };
    }

    // The tracking adapter is borrowed by the durable pipeline. Remove its
    // target before the native source object can disappear, so no lifetime
    // interval contains a dangling XrSession-backed pointer.
    if (!m_oldIslandRetired) {
        m_trackingBinding.unbind();
        if (presentation) {
            const VkResult retirement = presentation->retire();
            if (retirement != VK_SUCCESS && retirement != VK_ERROR_DEVICE_LOST) {
                m_transaction.abort();
                return {
                    QuestRecoveryProgress::Failed,
                    retirement,
                    presentation->generation(),
                    "Quest presentation-island retirement failed",
                };
            }
            presentation.reset();
        }
        m_oldIslandRetired = true;
    } else if (presentation) {
        // A retry must never coexist with a live unpublished candidate.
        m_transaction.abort();
        return {
            QuestRecoveryProgress::Failed,
            VK_ERROR_INITIALIZATION_FAILED,
            candidateGeneration,
            "unexpected live Quest candidate during retry",
        };
    }

    // Own the candidate-failure transition in one place. In particular, a
    // permanent rejection must release the frozen recipe and clear pending,
    // rather than keeping the host in an unrecoverable retry transaction.
    const auto candidateFailed = [&](VkResult result, const char* detail,
                                     bool mayRetry,
                                     std::optional<std::int32_t> xrResult = {}) noexcept
        -> QuestRecoveryResult {
        m_retryXRResult = xrResult;
        if (m_transaction.deferOrAbort(mayRetry, /*useBackoff=*/true)) {
            return {
                QuestRecoveryProgress::RetryDeferred,
                result,
                candidateGeneration,
                detail,
                xrResult,
            };
        }
        return {
            QuestRecoveryProgress::Failed,
            result,
            candidateGeneration,
            detail,
            xrResult,
        };
    };

    m_transaction.beginAttempt();
    try {
        auto candidate = std::make_unique<QuestPresentationRuntime>(
            m_androidVm,
            m_androidActivity,
            m_transaction.candidateRecipe(),
            m_transaction.nextDeviceGeneration());

        // Publish lifetime in the safe order: first the complete runtime, then
        // the borrowed tracking target. TrackingPipeline will observe the
        // binding's new continuity generation on the next accepted live sample
        // and re-anchor kinematic/presentation histories exactly once.
        m_trackingBinding.bind(candidate->trackingSource());
        presentation = std::move(candidate);

        m_transaction.commitReplacement();
        m_oldIslandRetired = false;
        m_retryXRResult.reset();
        return {
            QuestRecoveryProgress::DeviceReconstructed,
            VK_SUCCESS,
            presentation->generation(),
            {},
        };
    } catch (const mgfx::vk::VulkanError& error) {
        return candidateFailed(error.result(), error.what(),
                               questReconstructionMayRetry(error.result()));
    } catch (const mgfx::vk::XRError& error) {
        return candidateFailed(VK_ERROR_INITIALIZATION_FAILED, error.what(),
                               questOpenXRReconstructionMayRetry(error.result()),
                               error.result());
    } catch (const mgfx::vk::FragmentDensityUnavailable& error) {
        return candidateFailed(VK_ERROR_INITIALIZATION_FAILED, error.what(),
                               questReconstructionMayRetry(error.reason()));
    } catch (const mgfx::vk::XRRequirementUnavailable& error) {
        return candidateFailed(VK_ERROR_INITIALIZATION_FAILED, error.what(), false);
    } catch (const std::logic_error& error) {
        // Invalid arguments, bounds and other program-contract failures are
        // not native availability faults. The frozen inputs cannot repair them.
        return candidateFailed(VK_ERROR_INITIALIZATION_FAILED, error.what(), false);
    } catch (const std::exception& error) {
        // Unclassified startup paths retain their existing bounded retries;
        // never infer a native result or policy by parsing what().
        return candidateFailed(VK_ERROR_INITIALIZATION_FAILED, error.what(), true);
    }
}

}  // namespace mdojo
