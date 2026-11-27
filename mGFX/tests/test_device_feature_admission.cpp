// Compile the production selection helper into this fixture so the query chain
// and score are exercised with controlled physical-device capabilities.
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
    auto* ids = static_cast<VkPhysicalDeviceIDProperties*>(properties->pNext);
    check(ids && ids->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, "missing UUID query");
    std::fill(std::begin(ids->deviceUUID), std::end(ids->deviceUUID), 0x42);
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

int main() {
    try {
        auto discrete = supported(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
        auto integrated = supported(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
        auto score = [](Candidate& c) { return mgfx::vk::scoreDevice(handle(c), VK_NULL_HANDLE, false); };
        check(score(discrete) > score(integrated) && score(integrated) > 0, "baseline ranking");
        discrete.core.independentBlend = VK_FALSE;
        const int forcedScore = score(discrete);
        check(forcedScore == 0, "forced candidate must fail the shared score predicate");
        enumerated = &discrete;
        mgfx::vk::PhysicalDeviceUuid uuid{};
        uuid.fill(0x42);
        for (bool selectByUuid : {false, true}) {
            bool refused = false;
            bool createCalled = false;
            try {
                mgfx::vk::Device device(VK_NULL_HANDLE, VK_NULL_HANDLE,
                    selectByUuid ? VK_NULL_HANDLE : handle(discrete), false,
                    false, false, [&](VkPhysicalDevice, const VkDeviceCreateInfo&, VkDevice&) {
                        createCalled = true;
                        return VK_ERROR_FEATURE_NOT_PRESENT;
                    }, {}, selectByUuid ? &uuid : nullptr);
            } catch (const std::runtime_error& error) {
                const std::string message = error.what();
                refused = message.find(selectByUuid ? "UUID-selected" : "forced physical device") != std::string::npos
                    && message.find("independent blend") != std::string::npos
                    && message.find("scalar block layout") != std::string::npos
                    && message.find("shader demote to helper invocation") != std::string::npos;
            }
            check(refused && !createCalled, "forced or UUID selection did not refuse unsupported device before creation");
        }
        Candidate* best = nullptr;
        int bestScore = 0;
        for (auto* c : {&discrete, &integrated}) {
            const int s = score(*c);
            if (s > bestScore) { bestScore = s; best = c; }
        }
        check(best == &integrated, "unsupported higher-score device displaced supported device");

        auto verifyMissing = [&](auto member, auto Candidate::*group) {
            auto c = supported(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
            (c.*group).*member = VK_FALSE;
            check(score(c) == 0, "missing required feature accepted");
        };
        verifyMissing(&VkPhysicalDeviceFeatures::independentBlend, &Candidate::core);
        verifyMissing(&VkPhysicalDeviceVulkan12Features::timelineSemaphore, &Candidate::f12);
        verifyMissing(&VkPhysicalDeviceVulkan12Features::descriptorIndexing, &Candidate::f12);
        verifyMissing(&VkPhysicalDeviceVulkan12Features::bufferDeviceAddress, &Candidate::f12);
        verifyMissing(&VkPhysicalDeviceVulkan12Features::scalarBlockLayout, &Candidate::f12);
        verifyMissing(&VkPhysicalDeviceVulkan13Features::dynamicRendering, &Candidate::f13);
        verifyMissing(&VkPhysicalDeviceVulkan13Features::synchronization2, &Candidate::f13);
        verifyMissing(&VkPhysicalDeviceVulkan13Features::shaderDemoteToHelperInvocation, &Candidate::f13);
        std::puts("device feature admission: score and query checks passed");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
