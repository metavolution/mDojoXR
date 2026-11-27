#pragma once
// Device-free Context fixture shared by isolated Buffer.cpp and MeshPass.cpp tests.
#include <vulkan/vulkan.h>
#include <filesystem>
#include <mutex>
#include <stdexcept>
namespace mgfx::vk {
struct QueueFamilyIndices { unsigned graphics = 0; unsigned transfer = 0; };
struct Device {
    bool external = true;
    bool multiDrawIndirect = true;
    bool drawIndirectFirstInstance = true;
    bool shaderClipDistance = true;
    bool textureFormatSupported = true;
    bool anisotropy = false;
    VkPhysicalDeviceMemoryProperties props{};
    VkPhysicalDeviceProperties physicalProps = [] {
        VkPhysicalDeviceProperties value{};
        value.limits.maxDrawIndirectCount = ~0u;
        return value;
    }();
    VkDevice logical() const { return reinterpret_cast<VkDevice>(1); }
    VkPhysicalDevice physical() const { return reinterpret_cast<VkPhysicalDevice>(1); }
    bool supportsExternalMemoryFd() const { return external; }
    bool supportsMultiDrawIndirect() const noexcept { return multiDrawIndirect; }
    bool supportsDrawIndirectFirstInstance() const noexcept { return drawIndirectFirstInstance; }
    bool supportsShaderClipDistance() const noexcept { return shaderClipDistance; }
    bool supportsTextureFormat(VkFormat, bool) const { return textureFormatSupported; }
    bool supportsAnisotropy() const { return anisotropy; }
    const auto& memoryProps() const { return props; }
    const auto& properties() const { return physicalProps; }
    QueueFamilyIndices families{};
    QueueFamilyIndices queueFamilies() const { return families; }
    VkQueue graphicsQueue() const { return {}; }
    // Mirror the real Device guard contract; no device is used by this fixture.
    std::unique_lock<std::mutex> lockGraphicsQueue() const {
        return std::unique_lock<std::mutex>(queueMutex);
    }
    mutable std::mutex queueMutex;
};
struct Context {
    Device dev;
    std::filesystem::path shaderDirectory;
    Device& device() { return dev; }
    const Device& device() const { return dev; }
    VkPipelineCache pipelineCache() const { return VK_NULL_HANDLE; }
    std::filesystem::path resolveShaderPath(const std::string& path) const { return shaderDirectory / path; }
    void recordNativeUploadHostStaging(VkDeviceSize) const noexcept {}
    void recordNativeUploadHostDirectWrite(VkDeviceSize) const noexcept {}
    void recordNativeUploadBufferCopy(VkDeviceSize) const noexcept {}
    void recordNativeUploadImageCopy(VkDeviceSize, bool = true) const noexcept {}
    VkResult allocateMemory(const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) const {
        return vkAllocateMemory(dev.logical(), info, callbacks, memory);
    }
    void freeMemory(VkDeviceMemory memory, const VkAllocationCallbacks* callbacks = nullptr) const {
        vkFreeMemory(dev.logical(), memory, callbacks);
    }
};
inline unsigned findMemoryType(const VkPhysicalDeviceMemoryProperties& props,
    unsigned bits, VkMemoryPropertyFlags flags) {
    for (unsigned i = 0; i < props.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) return i;
    throw std::runtime_error("no compatible memory type");
}
}
