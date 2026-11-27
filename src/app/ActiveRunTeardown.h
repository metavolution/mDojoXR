#pragma once

// Shared terminal transaction for presentation-backed active runs.
//
// Durable session termination is already resolved before this function runs.
// This helper owns only the host-neutral teardown ordering that Desktop and
// Quest must agree on:
//
//   settle/cancel device-backed captures
//     -> freeze "target not reached" screenshot evidence
//     -> stop transient audio callbacks/device
//     -> copy final source-continuity + graphics-control facts
//     -> explicitly retire the presentation island
//     -> publish a value-only retirement receipt
//
// PresentationRuntime is intentionally a structural template instead of a
// platform base class. Both current runtimes already expose frameLoop() and
// retire(); no virtual host framework or callback scheduler is introduced.

#include <vulkan/vulkan.h>

#include "app/GraphicsQualityControl.h"
#include "app/PresentationRetirement.h"
#include "app/SessionRunResult.h"
#include "audio/AudioEngine.h"
#include "session/TrackingSourceContinuity.h"

namespace mdojo {

template <typename PresentationRuntime>
void completeActiveRunTeardown(
    SessionRunResult& result,
    TrackingSourceContinuity sourceContinuity,
    audio::AudioEngine& audio,
    const GraphicsQualityControlSnapshot& graphicsQuality,
    PresentationRuntime* presentation) noexcept {
    // Capture callbacks can borrow ScreenshotEvidence. Settle or cancel them
    // while both the result and presentation island are still alive.
    if (presentation != nullptr) {
        if (!result.hostFailure) {
            const VkResult captureRetirement = presentation->frameLoop().finishCaptures();
            result.screenshotEvidence.settleAsyncPublication();
            if (captureRetirement != VK_SUCCESS) {
                // This is GPU retirement evidence, independent of whether a
                // screenshot was requested or its callback already finished.
                // Keep it before a later island wait can return success.
                result.recordPresentationRetirement(
                    static_cast<std::int32_t>(captureRetirement), "capture-readback-retirement");
                result.screenshotEvidence.markRetirementFailure();
            }
        } else {
            presentation->frameLoop().cancelCaptures();
        }
    }
    result.screenshotEvidence.settleAsyncPublication();
    result.screenshotEvidence.markNotReached();

    // Audio is presentation-only and may own a device callback thread. Stop it
    // before the GPU/XR presentation island is retired so no transient service
    // escapes the active-run lifetime.
    audio.stop();

    // Copy already-accepted facts, never reach back into a live session owner.
    // The small value snapshot also stays stable across cleanup callbacks.
    result.sourceContinuity = sourceContinuity;
    result.graphicsQuality = graphicsQuality;

    if (presentation == nullptr) return;

    // Retirement is operational evidence only. The caller may log/fail the
    // process later, but this receipt cannot rewrite the already-resolved
    // durable session termination reason. Always retire the island, even when
    // capture retirement already latched a failure; only reporting is sticky.
    result.recordPresentationRetirement(
        static_cast<std::int32_t>(presentation->retire()), "presentation-island-retirement");
}

}  // namespace mdojo
