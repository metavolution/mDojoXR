#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vulkan/vulkan.h>

namespace mgfx {
class Engine;
class Drawable;
class FrameSlotBufferCache;

enum class RenderBufferRole : std::uint8_t {
    Invalid = 0,
    Instances,
    CompactInstances,
    Vertices,
    DrawIndirect,
    DrawIndexedIndirect,
    IndexBuffer,
    WaterVertices,
};

// An immutable read selection, not a write/import capability. Its shared owner
// preserves the physical allocation; recording identity and live publication
// metadata prevent a saved view from authorizing a later frame or replacement.
// The bridge attests which canonical ABI it wrote; no GPU bytes are read back.
class RenderBufferView final {
public:
    RenderBufferView() = default;
    [[nodiscard]] bool validFor(Engine& engine) const noexcept;
    [[nodiscard]] RenderBufferRole role() const noexcept { return role_; }
    [[nodiscard]] VkDeviceSize byteSize() const noexcept { return bytes_; }
    [[nodiscard]] VkDeviceSize elementCount() const noexcept;
    [[nodiscard]] static VkDeviceSize elementSize(RenderBufferRole role) noexcept;

private:
    friend class FrameSlotBufferCache;
    friend class Drawable;
    [[nodiscard]] bool retainAndDeclare(Engine& engine) const;

    RenderBufferRole role_ = RenderBufferRole::Invalid;
    Engine* engine_ = nullptr;
    VkDevice device_ = VK_NULL_HANDLE;
    std::uint32_t frameSlot_ = 0U;
    std::uint64_t attempt_ = 0U;
    std::uint64_t generation_ = 0U;
    const std::uint64_t* liveGeneration_ = nullptr;
    const VkDeviceSize* liveBytes_ = nullptr;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceSize bytes_ = 0U;
    std::string_view resourceName_;
    std::shared_ptr<const void> owner_;
    std::uint64_t retainedBytes_ = 0U;
    std::uint64_t* readAttempt_ = nullptr;
    VkPipelineStageFlags2* readStage_ = nullptr;
    VkAccessFlags2* readAccess_ = nullptr;
};
} // namespace mgfx
