#include "mgfx/vk/PresentationRecovery.h"

#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"

#include <exception>

namespace mgfx::vk {

SurfaceRecoveryResult recoverPresentationSurface(
    Context& context,
    FrameLoop& frameLoop) {
    SurfaceRecoveryResult result{};
    result.surfaceGeneration = context.surfaceGeneration();

    const VkResult retirement = frameLoop.retireForSurfaceReplacement();
    if (retirement != VK_SUCCESS) {
        result.nativeResult = retirement;
        result.status = retirement == VK_ERROR_DEVICE_LOST
            ? SurfaceRecoveryStatus::DeviceReconstructionRequired
            : SurfaceRecoveryStatus::Failed;
        result.diagnostic = retirement == VK_ERROR_DEVICE_LOST
            ? "surface retirement observed device loss"
            : "surface retirement failed";
        return result;
    }

    try {
        const SurfaceReplacementOutcome replacement =
            context.replaceSurfaceForPresentation();
        result.nativeResult = replacement.result;
        result.surfaceGeneration = replacement.generation;

        switch (replacement.status) {
        case SurfaceReplacementStatus::Replaced:
            if (!frameLoop.resumeAfterSurfaceReplacement()) {
                result.status = SurfaceRecoveryStatus::Failed;
                result.diagnostic = "FrameLoop rejected surface-replacement resume";
                return result;
            }
            result.status = SurfaceRecoveryStatus::Recovered;
            result.diagnostic = "surface replaced on preserved Vulkan device";
            return result;
        case SurfaceReplacementStatus::PresentQueueUnsupported:
            result.status = SurfaceRecoveryStatus::DeviceReconstructionRequired;
            result.diagnostic =
                "replacement surface is incompatible with preserved present queue";
            return result;
        case SurfaceReplacementStatus::DeviceLost:
            result.status = SurfaceRecoveryStatus::DeviceReconstructionRequired;
            result.diagnostic = "device lost while validating replacement surface";
            return result;
        }
    } catch (const std::exception& error) {
        result.status = SurfaceRecoveryStatus::Failed;
        result.diagnostic = error.what();
        return result;
    } catch (...) {
        result.status = SurfaceRecoveryStatus::Failed;
        result.diagnostic = "unknown exception during surface replacement";
        return result;
    }

    result.status = SurfaceRecoveryStatus::Failed;
    result.diagnostic = "unclassified surface-replacement outcome";
    return result;
}

} // namespace mgfx::vk
