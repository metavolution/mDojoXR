#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

namespace mgfx::vk {

class Context;
class FrameLoop;

// Result of replacing a lost native presentation surface while preserving the
// current logical Vulkan device. Device reconstruction is intentionally a
// separate host transaction because every device-owned resource must retire.
enum class SurfaceRecoveryStatus : std::uint8_t {
    Recovered,
    DeviceReconstructionRequired,
    Failed,
};

struct SurfaceRecoveryResult final {
    SurfaceRecoveryStatus status = SurfaceRecoveryStatus::Failed;
    VkResult nativeResult = VK_SUCCESS;
    std::uint64_t surfaceGeneration = 0U;
    std::string diagnostic{};

    [[nodiscard]] bool recovered() const noexcept {
        return status == SurfaceRecoveryStatus::Recovered;
    }
};

// Generic same-device recovery transaction shared by flagship and experiment
// hosts:
//
//   retire frame/swapchain ownership
//     -> replace platform surface
//     -> validate preserved present queue
//     -> resume FrameLoop generation construction
//
// No semantic/simulation state is consulted or mutated here.
[[nodiscard]] SurfaceRecoveryResult recoverPresentationSurface(
    Context& context,
    FrameLoop& frameLoop);

} // namespace mgfx::vk
