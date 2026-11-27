// mgfx/vk/Buffer.h — VkBuffer + VkDeviceMemory RAII wrapper.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// A Buffer holds a contiguous block of GPU memory and a VkBuffer handle.
// Memory access intent at construction:
//
//   HostVisible — VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
//                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
//                 → mapped() returns a writable pointer; ideal for UBOs
//                   that change every frame and small staging buffers.
//   HostReadback — same coherent mapping, preferring HOST_CACHED memory
//                 for CPU reads after GPU retirement. Falls back to the
//                 existing coherent type when no cached coherent type fits.
//
//   DeviceLocal — VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
//                 → not mapped; populate via a staging upload
//                   (`uploadStaged()`); ideal for VBO/IBO/textures.
//
// Persistent mapping for HostVisible: we map once at create time and keep
// the pointer; many vendors (NVIDIA, AMD) handle this efficiently and it
// removes the per-frame map/unmap dance.
//
// Phase 1 keeps the implementation simple: one VkDeviceMemory per Buffer.
// Phase 2+ may swap in VMA for sub-allocation.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <cstddef>
#include <cstdint>

#include <vulkan/vulkan.h>

namespace mgfx::vk {

class Context;

enum class BufferLocation {
    HostVisible,   // mappable, host-coherent
    DeviceLocal,   // GPU-only (use uploadStaged to fill)
    HostReadback,  // mappable, host-coherent; prefer CPU-cached reads
};

class Buffer {
public:
    Buffer(Context& ctx,
           VkDeviceSize size,
           VkBufferUsageFlags usage,
           BufferLocation location,
           bool exportFd = false);
    ~Buffer();

    Buffer(const Buffer&)            = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&&) noexcept;
    Buffer& operator=(Buffer&&) noexcept;

    VkBuffer       handle() const noexcept { return m_buffer; }
    VkDeviceSize   size()   const noexcept { return m_size;   }
    // Effective native usage, including TRANSFER_DST added for DeviceLocal.
    VkBufferUsageFlags usage() const noexcept { return m_usage; }
    BufferLocation location() const noexcept { return m_location; }
    [[nodiscard]] bool belongsTo(const Context& context) const noexcept { return m_ctx == &context; }

    // For HostVisible/HostReadback buffers only. nullptr otherwise.
    void* mapped() const noexcept { return m_mapped; }

    // Get the opaque FD for external memory export (requires exportFd = true at creation).
    int exportFd() const;

    // Convenience: copy `bytes` bytes from `src` to mapped().
    // Throws if not HostVisible or if bytes > size.
    void write(const void* src, VkDeviceSize bytes, VkDeviceSize offset = 0);
    // For the staging helpers and FrameSlotBufferCache, which account for the
    // same host writes separately. Otherwise prefer write(). Same validation.
    void writeUncounted(const void* src, VkDeviceSize bytes, VkDeviceSize offset = 0);

    // Upload device-local data via a temporary staging buffer + single-time
    // command. Throws if the buffer is HostVisible (just write() instead).
    void uploadStaged(const void* src, VkDeviceSize bytes, VkDeviceSize offset = 0);

private:
    void destroy() noexcept;

    Context*        m_ctx      = nullptr;
    VkBuffer        m_buffer   = VK_NULL_HANDLE;
    VkDeviceMemory  m_memory   = VK_NULL_HANDLE;
    VkDeviceSize    m_size     = 0;
    VkBufferUsageFlags m_usage = 0;
    BufferLocation  m_location = BufferLocation::HostVisible;
    void*           m_mapped   = nullptr;
    bool            m_exportedFd = false;
};

}  // namespace mgfx::vk
