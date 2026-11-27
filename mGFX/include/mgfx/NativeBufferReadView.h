#pragma once

#include <cstdint>
#include <memory>
#include <vulkan/vulkan.h>

namespace mgfx {
class Engine;
namespace vk { class Buffer; }
class NativeBufferReadLease;

// Opaque publication/handoff identity, interpreted by the importing adapter.
// These numbers describe a permitted read, never authorize producer execution.
struct NativeBufferReadIdentity {
    std::uint64_t allocation = 0U;
    std::uint64_t handoff = 0U;
    std::uint64_t publication = 0U;
    std::uint32_t slot = ~0U;
};

// A transport-authorized read selection for one Engine recording. Subviews
// preserve that permission/owner while narrowing descriptor and graph ranges.
// There is deliberately no public constructor from a raw VkBuffer.
// Owner-thread API: Engine/Context outlive these selections and native owners.
class NativeBufferReadView final {
public:
    NativeBufferReadView() = default;
    [[nodiscard]] bool validFor(Engine& engine) const noexcept;
    [[nodiscard]] bool retain(Engine& engine) const;
    [[nodiscard]] NativeBufferReadIdentity identity() const noexcept;
    [[nodiscard]] NativeBufferReadView subview(VkDeviceSize offset,
                                              VkDeviceSize bytes) const noexcept;
    [[nodiscard]] VkDescriptorBufferInfo binding() const noexcept;

private:
    friend class NativeBufferReadLease;
    std::shared_ptr<const NativeBufferReadLease> lease_;
    VkDeviceSize offset_ = 0U;
    VkDeviceSize bytes_ = 0U;
};

// Trusted native adapters implement only the live read-permission check. The
// allocation owner and its fixed byte charge are retained independently of the
// adapter/view. A shared owner proves lifetime; authorized() additionally proves
// that this exact handoff has not been recycled, reset or quarantined.
class NativeBufferReadLease : public std::enable_shared_from_this<NativeBufferReadLease> {
public:
    virtual ~NativeBufferReadLease() = default;
    NativeBufferReadLease(const NativeBufferReadLease&) = delete;
    NativeBufferReadLease& operator=(const NativeBufferReadLease&) = delete;
    [[nodiscard]] NativeBufferReadView view(Engine& engine) const noexcept;

protected:
    NativeBufferReadLease(Engine& engine, const vk::Buffer& buffer,
                         std::shared_ptr<const void> allocationOwner,
                         std::uint64_t retainedBytes,
                         NativeBufferReadIdentity identity) noexcept;
    [[nodiscard]] virtual bool authorized() const noexcept = 0;

private:
    friend class NativeBufferReadView;
    [[nodiscard]] bool validFor(Engine& engine) const noexcept;
    Engine* engine_ = nullptr;
    VkDevice device_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceSize bytes_ = 0U;
    std::uint32_t frameSlot_ = ~0U;
    std::uint64_t attempt_ = 0U;
    std::shared_ptr<const void> owner_;
    std::uint64_t retainedBytes_ = 0U;
    NativeBufferReadIdentity identity_{};
};
} // namespace mgfx
