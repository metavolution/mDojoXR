// Buffer.cpp — VkBuffer + VkDeviceMemory wrapper.

#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "ColdGraphicsCommands.h"

#include <cstring>
#include <stdexcept>

namespace mgfx::vk {

namespace {

VkMemoryPropertyFlags propertiesFor(BufferLocation loc) {
    switch (loc) {
        case BufferLocation::HostVisible:
        case BufferLocation::HostReadback:
            return VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                 | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        case BufferLocation::DeviceLocal:
            return VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    }
    return VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
}

template <typename Ctx>
VkResult allocateContextMemory(Ctx& ctx,
                               const VkMemoryAllocateInfo* mai,
                               const VkAllocationCallbacks* callbacks,
                               VkDeviceMemory* memory) {
    if constexpr (requires { ctx.allocateMemory(mai, callbacks, memory); }) {
        return ctx.allocateMemory(mai, callbacks, memory);
    } else {
        return vkAllocateMemory(ctx.device().logical(), mai, callbacks, memory);
    }
}

template <typename Ctx>
void freeContextMemory(Ctx& ctx, VkDeviceMemory memory) noexcept {
    if constexpr (requires { ctx.freeMemory(memory); }) {
        ctx.freeMemory(memory);
    } else {
        vkFreeMemory(ctx.device().logical(), memory, nullptr);
    }
}

template <typename Ctx>
void recordDirectWrite(Ctx& ctx, VkDeviceSize bytes) noexcept {
    if constexpr (requires { ctx.recordNativeUploadHostDirectWrite(bytes); }) {
        ctx.recordNativeUploadHostDirectWrite(bytes);
    }
}

template <typename Ctx>
void recordStagingWrite(Ctx& ctx, VkDeviceSize bytes) noexcept {
    if constexpr (requires { ctx.recordNativeUploadHostStaging(bytes); }) {
        ctx.recordNativeUploadHostStaging(bytes);
    }
}

template <typename Ctx>
void recordBufferCopy(Ctx& ctx, VkDeviceSize bytes) noexcept {
    if constexpr (requires { ctx.recordNativeUploadBufferCopy(bytes); }) {
        ctx.recordNativeUploadBufferCopy(bytes);
    }
}

}  // namespace

Buffer::Buffer(Context& ctx, VkDeviceSize size,
               VkBufferUsageFlags usage, BufferLocation location, bool exportFd)
    : m_ctx(&ctx), m_size(size), m_usage(usage), m_location(location),
      m_exportedFd(exportFd) {

    auto& dev = ctx.device();

    // For DeviceLocal buffers we need TRANSFER_DST so uploadStaged() can
    // copy into them. We add it unconditionally — it doesn't hurt and
    // simplifies the API.
    if (location == BufferLocation::DeviceLocal) {
        m_usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }

    VkBufferCreateInfo bci{};
    bci.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size        = size;
    bci.usage       = m_usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    
    if (exportFd && !ctx.device().supportsExternalMemoryFd()) {
        throw std::runtime_error("Buffer created with exportFd=true, but VK_KHR_external_memory_fd is not supported");
    }

    VkExternalMemoryBufferCreateInfo extBufInfo{};
    if (exportFd) {
        extBufInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
        extBufInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;
        bci.pNext = &extBufInfo;
    }

    // A failed constructor has no destructor. Adopt only successful outputs,
    // then unwind acquired resources in the same order as normal destruction.
    try {
        VkBuffer buffer = VK_NULL_HANDLE;
        VK_CHECK(vkCreateBuffer(dev.logical(), &bci, nullptr, &buffer));
        m_buffer = buffer;

        VkMemoryRequirements memReq{};
        vkGetBufferMemoryRequirements(dev.logical(), m_buffer, &memReq);

        VkMemoryAllocateInfo mai{};
        mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize  = memReq.size;
        // Upload mappings favor sequential CPU writes. Readback has the
        // opposite direction: byte-wise image inspection on uncached/BAR
        // memory can stall the host for seconds. Coherence remains mandatory,
        // so this preference never introduces an unowned invalidate operation.
        auto compatibleTypes = memReq.memoryTypeBits;
        if (location == BufferLocation::HostReadback) {
            const auto& properties = dev.memoryProps();
            const auto wanted = propertiesFor(location) | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
            std::uint32_t cachedTypes = 0;
            for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i)
                if ((compatibleTypes & (1u << i)) &&
                    (properties.memoryTypes[i].propertyFlags & wanted) == wanted)
                    cachedTypes |= 1u << i;
            if (cachedTypes) compatibleTypes = cachedTypes;
        }
        mai.memoryTypeIndex = findMemoryType(dev.memoryProps(),
                                              compatibleTypes,
                                              propertiesFor(location));

        VkExportMemoryAllocateInfo extMemAllocInfo{};
        if (exportFd) {
            extMemAllocInfo.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
            extMemAllocInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;
            mai.pNext = &extMemAllocInfo;
        }

        VkDeviceMemory memory = VK_NULL_HANDLE;
        VK_CHECK(allocateContextMemory(ctx, &mai, nullptr, &memory));
        m_memory = memory;
        VK_CHECK(vkBindBufferMemory(dev.logical(), m_buffer, m_memory, 0));

        if (location == BufferLocation::HostVisible || location == BufferLocation::HostReadback) {
            void* mapped = nullptr;
            VK_CHECK(vkMapMemory(dev.logical(), m_memory, 0, size, 0, &mapped));
            m_mapped = mapped;
        }
    } catch (...) {
        destroy();
        throw;
    }
}

Buffer::~Buffer() { destroy(); }

Buffer::Buffer(Buffer&& o) noexcept
    : m_ctx(o.m_ctx), m_buffer(o.m_buffer), m_memory(o.m_memory),
      m_size(o.m_size), m_usage(o.m_usage), m_location(o.m_location), m_mapped(o.m_mapped),
      m_exportedFd(o.m_exportedFd) {
    o.m_ctx    = nullptr;
    o.m_buffer = VK_NULL_HANDLE;
    o.m_memory = VK_NULL_HANDLE;
    o.m_size   = 0;
    o.m_usage  = 0;
    o.m_mapped = nullptr;
    o.m_exportedFd = false;
}

Buffer& Buffer::operator=(Buffer&& o) noexcept {
    if (this != &o) {
        destroy();
        m_ctx     = o.m_ctx;
        m_buffer  = o.m_buffer;
        m_memory  = o.m_memory;
        m_size    = o.m_size;
        m_usage   = o.m_usage;
        m_location = o.m_location;
        m_mapped  = o.m_mapped;
        m_exportedFd = o.m_exportedFd;
        o.m_ctx    = nullptr;
        o.m_buffer = VK_NULL_HANDLE;
        o.m_memory = VK_NULL_HANDLE;
        o.m_size   = 0;
        o.m_usage  = 0;
        o.m_mapped = nullptr;
        o.m_exportedFd = false;
    }
    return *this;
}

void Buffer::destroy() noexcept {
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    if (dev == VK_NULL_HANDLE) return;
    if (m_mapped) {
        vkUnmapMemory(dev, m_memory);
        m_mapped = nullptr;
    }
    if (m_buffer) { vkDestroyBuffer(dev, m_buffer, nullptr); m_buffer = VK_NULL_HANDLE; }
    if (m_memory) { freeContextMemory(*m_ctx, m_memory);     m_memory = VK_NULL_HANDLE; }
}

void Buffer::write(const void* src, VkDeviceSize bytes, VkDeviceSize offset) {
    writeUncounted(src, bytes, offset);
    if (m_ctx) recordDirectWrite(*m_ctx, bytes);
}

void Buffer::writeUncounted(const void* src, VkDeviceSize bytes, VkDeviceSize offset) {
    if (m_location != BufferLocation::HostVisible) {
        throw std::runtime_error("Buffer::write requires HostVisible location");
    }
    // Subtraction after the offset check cannot wrap like offset + bytes.
    if (offset > m_size || bytes > m_size - offset) {
        throw std::runtime_error("Buffer::write out of bounds");
    }
    if (bytes == 0) return;
    if (!src) throw std::invalid_argument("Buffer::write requires source data");
    std::memcpy(static_cast<char*>(m_mapped) + offset, src, bytes);
    // HOST_COHERENT memory is auto-flushed; no vkFlushMappedMemoryRanges.
}

void Buffer::uploadStaged(const void* src, VkDeviceSize bytes, VkDeviceSize offset) {
    if (m_location != BufferLocation::DeviceLocal) {
        throw std::runtime_error("Buffer::uploadStaged requires DeviceLocal location");
    }
    if (offset > m_size || bytes > m_size - offset) {
        throw std::runtime_error("Buffer::uploadStaged out of bounds");
    }
    if (bytes == 0) return;
    if (!src) throw std::invalid_argument("Buffer::uploadStaged requires source data");
    auto& dev = m_ctx->device();

    Buffer staging(*m_ctx, bytes,
                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                   BufferLocation::HostVisible);
    // Staging host writes are accounted as upload staging, not direct writes.
    staging.writeUncounted(src, bytes, 0);
    recordStagingWrite(*m_ctx, bytes);

    // Declared after staging: commands retire before staging is destroyed.
    ColdGraphicsCommands commands(dev);
    const VkCommandBuffer cmd = commands.commandBuffer();

    VkBufferCopy region{};
    region.srcOffset = 0;
    region.dstOffset = offset;
    region.size      = bytes;
    vkCmdCopyBuffer(cmd, staging.handle(), m_buffer, 1, &region);

    commands.submitAndWait();
    recordBufferCopy(*m_ctx, bytes);
}

}  // namespace mgfx::vk

namespace mgfx::vk {
int Buffer::exportFd() const {
    if (!m_exportedFd || !m_ctx || !m_memory) return -1;
    VkMemoryGetFdInfoKHR fdInfo{};
    fdInfo.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    fdInfo.memory = m_memory;
    fdInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

    auto vkGetMemoryFdKHR = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(m_ctx->device().logical(), "vkGetMemoryFdKHR");
    if (!vkGetMemoryFdKHR) return -1;

    int fd = -1;
    if (vkGetMemoryFdKHR(m_ctx->device().logical(), &fdInfo, &fd) != VK_SUCCESS) {
        return -1;
    }
    return fd;
}
} // namespace mgfx::vk
