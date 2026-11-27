#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vulkan/vulkan.h>

namespace mgfx {
class Engine;
namespace vk { class Buffer; class Pipeline; }

// A bounded native resource island for storage-buffer presentation derivatives.
// Each kernel has contiguous storage bindings, one descriptor per frame slot,
// and optional slot-local scratch. Domain equations and dispatch stay outside.
class StorageComputeResources final : public std::enable_shared_from_this<StorageComputeResources> {
public:
    struct KernelSpec {
        std::string_view shader;
        std::uint32_t storageBindings = 0U;
        std::uint32_t pushConstantBytes = 0U;
    };
    struct ScratchSpec {
        VkDeviceSize bytes = 0U;
        VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    };

    // Complete candidate or nullptr. Failure does not mutate an existing owner.
    [[nodiscard]] static std::shared_ptr<StorageComputeResources> create(
        Engine& engine, std::span<const KernelSpec> kernels,
        std::span<const ScratchSpec> scratch = {}) noexcept;
    ~StorageComputeResources();
    StorageComputeResources(const StorageComputeResources&) = delete;
    StorageComputeResources& operator=(const StorageComputeResources&) = delete;

    [[nodiscard]] bool matches(Engine& engine) const noexcept;
    // Lease before descriptor mutation or deferred recording. No global wait.
    [[nodiscard]] bool retainCurrent(Engine& engine);
    [[nodiscard]] std::uint32_t slotCount() const noexcept;
    [[nodiscard]] VkDescriptorSet descriptor(std::uint32_t kernel, std::uint32_t slot) const noexcept;
    [[nodiscard]] const vk::Pipeline* pipeline(std::uint32_t kernel) const noexcept;
    [[nodiscard]] vk::Buffer* scratch(std::uint32_t slot, std::uint32_t index = 0U) const noexcept;
    [[nodiscard]] const std::string& slotName(std::uint32_t slot) const noexcept;

private:
    StorageComputeResources() = default;
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace mgfx
