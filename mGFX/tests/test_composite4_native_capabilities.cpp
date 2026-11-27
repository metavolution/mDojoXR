// Exercise production device and image queries using controlled Vulkan stubs.
#include "../src/vk/Context.cpp"

#include <cstdio>
#include <stdexcept>

namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult, const char*, int) {
    throw std::runtime_error("unexpected Vulkan query failure");
}
}

namespace {
struct Candidate {
    VkPhysicalDeviceType type;
    VkPhysicalDeviceFeatures core{};
    VkPhysicalDeviceVulkan12Features f12{};
    VkPhysicalDeviceVulkan13Features f13{};
};
Candidate* candidate(VkPhysicalDevice device) { return reinterpret_cast<Candidate*>(device); }
VkPhysicalDevice handle(Candidate& c) { return reinterpret_cast<VkPhysicalDevice>(&c); }
Candidate* enumerated = nullptr;
VkResolveModeFlags resolveModes = VK_RESOLVE_MODE_MAX_BIT;
VkFormatFeatureFlags formatFeatures = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
VkImageUsageFlags lastUsage = 0;
VkExtent3D imageMaxExtent{2048, 2048, 1};
VkResult imageResult = VK_SUCCESS;
std::uint32_t imageMaxMips = 3;
VkDeviceSize imageMaxResource = 1ull << 30;
VkSampleCountFlags imageSamples = 5;
VkResult captureResult = VK_SUCCESS;
std::uint32_t captureMaxMips = 3;
VkDeviceSize captureMaxResource = 1ull << 30;
VkSampleCountFlags captureSamples = 5;
VkResult intervalResult = VK_SUCCESS;
VkDeviceSize intervalMaxResource = 1ull << 30;
VkSampleCountFlags intervalSamples = 1;
VkSampleCountFlags sampledDepthSamples = 5;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
Candidate supported(VkPhysicalDeviceType type) {
    Candidate c{};
    c.type = type;
    c.core.independentBlend = VK_TRUE;
    c.f12.timelineSemaphore = VK_TRUE;
    c.f12.descriptorIndexing = VK_TRUE;
    c.f12.bufferDeviceAddress = VK_TRUE;
    c.f12.scalarBlockLayout = VK_TRUE;
    c.f13.dynamicRendering = VK_TRUE;
    c.f13.synchronization2 = VK_TRUE;
    c.f13.shaderDemoteToHelperInvocation = VK_TRUE;
    return c;
}
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(
        VkInstance, std::uint32_t* count, VkPhysicalDevice* devices) {
    *count = 1;
    if (devices) devices[0] = handle(*enumerated);
    return VK_SUCCESS;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(
        VkPhysicalDevice, VkPhysicalDeviceProperties2* properties) {
    auto* resolve = static_cast<VkPhysicalDeviceDepthStencilResolveProperties*>(properties->pNext);
    check(resolve && resolve->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES, "missing resolve properties");
    resolve->supportedDepthResolveModes = resolveModes;
    auto& limits = properties->properties.limits;
    limits.maxFramebufferWidth = limits.maxFramebufferHeight = limits.maxImageDimension2D = 4096;
    limits.framebufferColorSampleCounts = limits.framebufferDepthSampleCounts = limits.framebufferStencilSampleCounts = 5;
    limits.sampledImageColorSampleCounts = limits.sampledImageStencilSampleCounts = 5;
    limits.storageImageSampleCounts = 1;
    limits.sampledImageDepthSampleCounts = sampledDepthSamples;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(
        VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* properties) {
    *properties = {};
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(
        VkPhysicalDevice device, VkPhysicalDeviceProperties* props) {
    *props = {};
    props->apiVersion = VK_API_VERSION_1_3;
    props->deviceType = candidate(device)->type;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(
        VkPhysicalDevice, std::uint32_t* count, VkQueueFamilyProperties* properties) {
    *count = 1;
    if (properties) {
        properties[0] = {};
        properties[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_TRANSFER_BIT;
        properties[0].queueCount = 1;
    }
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceSupportKHR(
        VkPhysicalDevice, std::uint32_t, VkSurfaceKHR, VkBool32* supported) {
    *supported = VK_TRUE;
    return VK_SUCCESS;
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(
        VkPhysicalDevice, const char*, std::uint32_t* count, VkExtensionProperties*) {
    *count = 0;
    return VK_SUCCESS;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(
        VkPhysicalDevice device, VkPhysicalDeviceFeatures2* features) {
    const auto& c = *candidate(device);
    check(features->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, "missing core feature query");
    if (!features->pNext) { features->features = c.core; return; }
    auto* f13 = static_cast<VkPhysicalDeviceVulkan13Features*>(features->pNext);
    check(f13 && f13->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
          "missing Vulkan 1.3 query");
    auto* f12 = static_cast<VkPhysicalDeviceVulkan12Features*>(f13->pNext);
    check(f12 && f12->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
          "missing Vulkan 1.2 query");
    features->features = c.core;
    f12->timelineSemaphore = c.f12.timelineSemaphore;
    f12->descriptorIndexing = c.f12.descriptorIndexing;
    f12->bufferDeviceAddress = c.f12.bufferDeviceAddress;
    f12->scalarBlockLayout = c.f12.scalarBlockLayout;
    f13->dynamicRendering = c.f13.dynamicRendering;
    f13->synchronization2 = c.f13.synchronization2;
    f13->shaderDemoteToHelperInvocation = c.f13.shaderDemoteToHelperInvocation;
}


extern "C" VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue* q) { *q = VK_NULL_HANDLE; }
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks*) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* p) { *p = {}; p->optimalTilingFeatures = formatFeatures; }
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags, VkImageFormatProperties* p) {
    check(type == VK_IMAGE_TYPE_2D && tiling == VK_IMAGE_TILING_OPTIMAL && flags == 0, "wrong native tuple");
    lastUsage = usage;
    *p = {}; p->maxExtent = imageMaxExtent; p->maxMipLevels = imageMaxMips; p->maxArrayLayers = 1;
    p->maxResourceSize = imageMaxResource; p->sampleCounts = imageSamples;
    if (usage == (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) {
        p->maxMipLevels = captureMaxMips; p->maxResourceSize = captureMaxResource; p->sampleCounts = captureSamples;
        return captureResult;
    }
    if (usage == (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) {
        p->maxResourceSize = intervalMaxResource; p->sampleCounts = intervalSamples;
        return intervalResult;
    }
    return imageResult;
}
int main() {
    try {
        auto c = supported(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU); enumerated = &c;
        auto create = [](VkPhysicalDevice, const VkDeviceCreateInfo&, VkDevice& out) { out = reinterpret_cast<VkDevice>(1); return VK_SUCCESS; };
        mgfx::vk::Device device(VK_NULL_HANDLE, VK_NULL_HANDLE, handle(c), false, false, false, create);
        check(device.supportsConservativeDepthResolve(), "MAX not advertised");
        resolveModes = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
        check(device.supportsConservativeDepthResolve(), "resolve capability not immutable");
        mgfx::vk::Device noMax(VK_NULL_HANDLE, VK_NULL_HANDLE, handle(c), false, false, false, create);
        check(!noMax.supportsConservativeDepthResolve(), "missing MAX accepted");
        const VkExtent2D extent{1280, 720};
        check(!device.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT, extent), "missing MIN accepted");
        resolveModes = VK_RESOLVE_MODE_MIN_BIT;
        mgfx::vk::Device minOnly(VK_NULL_HANDLE, VK_NULL_HANDLE, handle(c), false, false, false, create);
        VkDeviceSize mixedBytes = 0;
        check(!minOnly.supportsConservativeDepthResolve() &&
              minOnly.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT, extent, &mixedBytes) &&
              mixedBytes == imageMaxResource && lastUsage == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
              "MIN must be independent of MAX and exact attachment tuple");
        resolveModes = VK_RESOLVE_MODE_MAX_BIT;
        check(minOnly.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT, extent), "MIN snapshot changed");
        check(!minOnly.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT_S8_UINT, extent), "mixed stencil accepted");
        check(!minOnly.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT, {0,720}), "mixed zero extent accepted");
        imageSamples = VK_SAMPLE_COUNT_1_BIT;
        check(!minOnly.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT, extent), "missing mixed 4x accepted");
        imageSamples = VK_SAMPLE_COUNT_4_BIT;
        check(!minOnly.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT, extent), "missing mixed 1x accepted");
        imageSamples = 5;
        imageMaxResource = 0;
        check(!minOnly.supportsCompositeTranslucentDepth(VK_FORMAT_D32_SFLOAT, extent), "mixed zero resource limit accepted");
        imageMaxResource = 1ull << 30;
        const auto color = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        const auto depth = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        check(device.imageSampleCounts(VK_FORMAT_R16G16B16A16_SFLOAT, color, extent) == 5 && lastUsage == color, "color tuple");
        check(device.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth, extent) == 5 && lastUsage == depth, "depth tuple");
        sampledDepthSamples = VK_SAMPLE_COUNT_1_BIT;
        mgfx::vk::Device limited(VK_NULL_HANDLE, VK_NULL_HANDLE, handle(c), false, false, false, create);
        check(limited.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth, extent) == VK_SAMPLE_COUNT_1_BIT,
              "sampled depth sample limit ignored");
        check(!device.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth, {0, 720}), "zero extent accepted");
        check(!device.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth, {2049, 720}), "tuple extent limit ignored");
        check(!device.imageSampleCounts(VK_FORMAT_UNDEFINED, depth, extent), "undefined format accepted");
        check(!device.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, extent), "transient accepted");
        check(!device.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent), "conflicting roles accepted");
        formatFeatures &= ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        check(!device.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth, extent), "missing sampled feature accepted");
        formatFeatures |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        formatFeatures &= ~VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
        check(!device.imageSampleCounts(VK_FORMAT_R16G16B16A16_SFLOAT, color, extent), "missing transfer feature accepted");
        formatFeatures |= VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
        VkDeviceSize maxBytes = 0;
        constexpr auto format = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr auto captureUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        check(device.supportsOpaqueSceneCapture(format, extent, {640, 360}, 3, true, &maxBytes) &&
              maxBytes == imageMaxResource && lastUsage == captureUsage, "half capture tuple");
        check(device.supportsOpaqueSceneCapture(format, extent, extent, 3, false), "reference capture tuple");
        check(!device.supportsOpaqueSceneCapture(format, extent, {641,360}, 3, true), "wrong half extent accepted");
        check(!device.supportsOpaqueSceneCapture(format, extent, {640,360}, 4, true), "native mip limit ignored");
        check(device.supportsOpaqueSceneCapture(format, {1279,719}, {639,359}, 3, true), "odd extent not floored");
        check(!device.supportsOpaqueSceneCapture(format, {1,1}, {1,1}, 2, true), "mathematically invalid mips accepted");
        for (auto feature : {VK_FORMAT_FEATURE_TRANSFER_DST_BIT, VK_FORMAT_FEATURE_BLIT_SRC_BIT,
                             VK_FORMAT_FEATURE_BLIT_DST_BIT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT}) {
            formatFeatures &= ~feature;
            maxBytes = 5;
            check(!device.supportsOpaqueSceneCapture(format, extent, {640,360}, 3, true, &maxBytes) &&
                  maxBytes == 0, "missing capture feature accepted");
            formatFeatures |= feature;
        }
        formatFeatures &= ~VK_FORMAT_FEATURE_BLIT_SRC_BIT;
        check(device.supportsOpaqueSceneCapture(format, {1,1}, {1,1}, 1, false), "unneeded blit feature rejected copy");
        formatFeatures |= VK_FORMAT_FEATURE_BLIT_SRC_BIT;
        formatFeatures &= ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        check(!device.supportsOpaqueSceneCapture(format, {1,1}, {1,1}, 1, false), "linear sampler feature missing");
        formatFeatures |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        captureMaxResource = 0;
        check(!device.supportsOpaqueSceneCapture(format, extent, extent, 3, false), "zero capture resource limit accepted");
        captureMaxResource = 1ull << 30;
        captureSamples = VK_SAMPLE_COUNT_4_BIT;
        check(!device.supportsOpaqueSceneCapture(format, extent, extent, 3, false), "capture missing single sample accepted");
        captureSamples = 5;
        captureResult = VK_ERROR_FORMAT_NOT_SUPPORTED;
        check(!device.supportsOpaqueSceneCapture(format, extent, extent, 3, false), "failed capture tuple accepted");
        captureResult = VK_SUCCESS;
        maxBytes = 0;
        check(device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, extent, &maxBytes) &&
              maxBytes == intervalMaxResource && lastUsage == (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT),
              "depth interval tuple");
        check(!limited.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, extent), "missing 4x sampled depth accepted");
        check(!device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT_S8_UINT, extent), "stencil interval accepted");
        check(!device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, {0,720}), "zero interval extent accepted");
        formatFeatures &= ~VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
        check(!device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, extent), "missing interval storage feature accepted");
        formatFeatures |= VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
        formatFeatures &= ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        check(!device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, extent), "missing sampled feature accepted for interval");
        formatFeatures |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        intervalMaxResource = 0;
        check(!device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, extent), "zero interval resource limit accepted");
        intervalMaxResource = 1ull << 30;
        intervalSamples = VK_SAMPLE_COUNT_4_BIT;
        check(!device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, extent), "interval missing 1x accepted");
        intervalSamples = 1;
        intervalResult = VK_ERROR_FORMAT_NOT_SUPPORTED;
        check(!device.supportsOpaqueDepthInterval(VK_FORMAT_D32_SFLOAT, extent), "failed interval tuple accepted");
        intervalResult = VK_SUCCESS;
        imageResult = VK_ERROR_FORMAT_NOT_SUPPORTED;
        check(!device.imageSampleCounts(VK_FORMAT_D32_SFLOAT, depth, extent), "failed native query accepted");
        std::puts("image capabilities: MAX, exact tuples and refusals passed");
    } catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
