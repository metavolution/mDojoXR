// mgfx/vk/Descriptor.h — declarative descriptor set layout + pool helpers.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Vulkan's descriptor model has three concepts:
//
//   VkDescriptorSetLayout — what shapes a set can have (bindings + types)
//   VkDescriptorPool      — a memory pool from which sets are allocated
//   VkDescriptorSet       — a concrete allocation, populated by vkUpdateDescriptorSets
//
// The helpers keep pool lifetime separate from individual set ownership:
//
//   DescriptorSetLayoutBuilder — fluent API to build a layout
//                                ("set 0: binding 0 UBO vert+frag, binding 1 sampler frag")
//
//   DescriptorAllocator        — owns one pool sized at construction.
//   OwnedDescriptorSet         — returns one set to its borrowed allocator;
//                                moving transfers ownership without allocation.
//
// Neither a set owner nor the allocator waits for the GPU. Callers retire native
// users before releasing sets or their referenced resources.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include <vulkan/vulkan.h>

namespace mgfx::vk {

class Context;
class OwnedDescriptorSet;

// ─── Layout builder ──────────────────────────────────────────────────────
class DescriptorSetLayoutBuilder {
public:
    DescriptorSetLayoutBuilder& addBinding(std::uint32_t binding,
                                           VkDescriptorType type,
                                           VkShaderStageFlags stages,
                                           std::uint32_t count = 1);

    VkDescriptorSetLayout build(VkDevice device) const;

private:
    std::vector<VkDescriptorSetLayoutBinding> m_bindings;
};

// ─── Pool wrapper ────────────────────────────────────────────────────────
class DescriptorAllocator {
public:
    DescriptorAllocator(Context& ctx,
                        std::uint32_t maxSets,
                        const std::vector<VkDescriptorPoolSize>& sizes);
    ~DescriptorAllocator();

    DescriptorAllocator(const DescriptorAllocator&)            = delete;
    DescriptorAllocator& operator=(const DescriptorAllocator&) = delete;

    VkDescriptorSet allocate(VkDescriptorSetLayout layout);
    // Prefer immediate ownership for candidate or generation-scoped sets.
    [[nodiscard]] OwnedDescriptorSet allocateOwned(VkDescriptorSetLayout layout);
    // The pool is created with FREE_DESCRIPTOR_SET_BIT so generation-scoped
    // resource owners can return abandoned/replaced sets without resetting
    // unrelated engine descriptors.  This is essential for transactional
    // renderer reconstruction: a failed candidate must consume no persistent
    // descriptor capacity.
    void            free(VkDescriptorSet set) noexcept;
    // Retired raw allocations may be recycled wholesale. No OwnedDescriptorSet
    // may remain live: resetting the pool would invalidate its owned handle.
    void            reset();
    VkDescriptorPool handle() const noexcept { return m_pool; }

private:
    Context*         m_ctx  = nullptr;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
};

// One set allocated from an existing pool, with no heap allocation or shared
// lifetime machinery. The allocator/device must outlive this owner. The pool
// must not be reset while it owns a set, and GPU users must be retired before
// reset/destruction. Referenced buffers/images and the layout are not owned here.
class OwnedDescriptorSet {
public:
    OwnedDescriptorSet() noexcept = default;
    ~OwnedDescriptorSet() { reset(); }

    OwnedDescriptorSet(const OwnedDescriptorSet&) = delete;
    OwnedDescriptorSet& operator=(const OwnedDescriptorSet&) = delete;

    OwnedDescriptorSet(OwnedDescriptorSet&& other) noexcept
        : m_allocator(std::exchange(other.m_allocator, nullptr)),
          m_set(std::exchange(other.m_set, VK_NULL_HANDLE)) {}

    OwnedDescriptorSet& operator=(OwnedDescriptorSet&& other) noexcept {
        if (this != &other) {
            reset();
            m_allocator = std::exchange(other.m_allocator, nullptr);
            m_set = std::exchange(other.m_set, VK_NULL_HANDLE);
        }
        return *this;
    }

    [[nodiscard]] VkDescriptorSet get() const noexcept { return m_set; }
    explicit operator bool() const noexcept { return m_set != VK_NULL_HANDLE; }

    void reset() noexcept {
        if (m_set != VK_NULL_HANDLE)
            m_allocator->free(std::exchange(m_set, VK_NULL_HANDLE));
        m_allocator = nullptr;
    }

private:
    friend class DescriptorAllocator;
    OwnedDescriptorSet(DescriptorAllocator& allocator, VkDescriptorSet set) noexcept
        : m_allocator(&allocator), m_set(set) {}

    DescriptorAllocator* m_allocator = nullptr; // borrowed, address-stable
    VkDescriptorSet m_set = VK_NULL_HANDLE;
};

inline OwnedDescriptorSet DescriptorAllocator::allocateOwned(VkDescriptorSetLayout layout) {
    // Allocation is the only throwing step; adoption immediately owns the result.
    return OwnedDescriptorSet(*this, allocate(layout));
}

}  // namespace mgfx::vk
