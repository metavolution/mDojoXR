#pragma once
// Native doubles for the real epiC transport TU. They never submit GPU work.
#include <vulkan/vulkan.h>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <unistd.h>
namespace feedback_fixture {
inline int anchor = -1, exportCalls = 0, failExport = 0, liveImages = 0;
inline bool throwExport = false;
inline std::uint64_t allocationBytes = (std::uint64_t{1} << 32) + 4096;
inline std::uintptr_t handleSequence = 10;
inline std::vector<int> exports;
inline std::vector<VkImageUsageFlags> usages;
inline int exportFd() {
    if (++exportCalls == failExport) {
        if (throwExport) throw std::runtime_error("injected export failure");
        return -1;
    }
    const int fd = ::dup(anchor);
    if (fd < 0) throw std::runtime_error("fixture dup failed");
    exports.push_back(fd);
    return fd;
}
}
namespace mgfx::vk {
class Device {
public:
    VkPhysicalDevice physical() const { return reinterpret_cast<VkPhysicalDevice>(1); }
    bool supportsExternalMemoryFd() const { return true; }
    bool supportsExternalSemaphoreFd() const { return true; }
    bool supportsExternalImageFd(VkFormat, VkImageType, VkImageTiling, VkImageUsageFlags) const { return true; }
};
class Context {
public:
    Device& device() { return device_; }
private:
    Device device_;
};
class Image {
public:
    struct CreateInfo {
        std::uint32_t width = 1, height = 1;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageUsageFlags usage = 0;
        VkFilter magFilter = VK_FILTER_LINEAR, minFilter = VK_FILTER_LINEAR;
        VkSamplerMipmapMode mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        VkSamplerAddressMode addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSamplerAddressMode addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        bool exportFd = false;
    };
    Image(Context&, const CreateInfo& info) : identity_(++feedback_fixture::handleSequence) {
        ++feedback_fixture::liveImages;
        feedback_fixture::usages.push_back(info.usage);
    }
    ~Image() { --feedback_fixture::liveImages; }
    std::uint64_t allocationSize() const { return feedback_fixture::allocationBytes; }
    std::uint32_t mipLevels() const { return 1; }
    int exportFd() const { return feedback_fixture::exportFd(); }
    void primeLayout(VkImageLayout layout) { if (layout != VK_IMAGE_LAYOUT_GENERAL) throw std::runtime_error("layout"); }
    VkSampler sampler() const { return reinterpret_cast<VkSampler>(identity_); }
    VkImageView view() const { return reinterpret_cast<VkImageView>(identity_); }
private:
    std::uintptr_t identity_;
};
class Semaphore {
public:
    Semaphore(Context&, bool) : identity_(++feedback_fixture::handleSequence) {}
    int exportFd() const { return feedback_fixture::exportFd(); }
    VkSemaphore handle() const { return reinterpret_cast<VkSemaphore>(identity_); }
private:
    std::uintptr_t identity_;
};
}
