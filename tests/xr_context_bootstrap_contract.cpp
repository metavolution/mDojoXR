// Link the production bootstrap to these fake entry points, never a loader or
// driver. Exercise API failures, the two enable2 result domains and ownership.
#include "mgfx/vk/XRContext.h"
#include "mgfx/vk/XRError.h"
#include "app/QuestRecoveryRetryPolicy.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#ifdef MGFX_ENABLE_XR
namespace {

using mgfx::vk::XRContext;
using mgfx::vk::XRError;

struct FakeRuntime {
    XrResult countResult = XR_SUCCESS;
    XrResult valuesResult = XR_SUCCESS;
    XrResult createResult = XR_SUCCESS;
    XrResult systemResult = XR_SUCCESS;
    XrResult procResult = XR_SUCCESS;
    XrResult apiResult = XR_SUCCESS;
    VkResult driverResult = VK_SUCCESS;
    XrVersion minimumVulkan = XR_MAKE_VERSION(1, 0, 0);
    XrVersion testedVulkan = XR_MAKE_VERSION(1, 3, 0);
    bool missingProc = false;
    bool omitVulkanEnable2 = false;
    int creates = 0;
    int systems = 0;
    int destroys = 0;
    int apiCalls = 0;
    int driverLookups = 0;
} fake;

int checks = 0;
int failures = 0;

void expect(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

template <typename Operation>
void expectXr(Operation operation, XrResult result, const char* name, bool mayRetry = false) {
    try {
        operation();
        expect(false, "failed XR API did not throw");
    } catch (const XRError& error) {
        expect(error.result() == static_cast<std::int32_t>(result),
               "native XR result changed");
        expect(std::strstr(error.what(), name) != nullptr,
               "failed operation was lost");
        expect(mdojo::questOpenXRReconstructionMayRetry(error.result()) == mayRetry,
               "typed native failure reached the wrong retry policy");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "  %s: %s\n", name, error.what());
        expect(false, "failed XR API lost its XRError type");
    }
}

template <typename Operation>
void expectRequirement(Operation operation, const char* diagnostic) {
    try {
        operation();
        expect(false, "unavailable requirement was accepted");
    } catch (const mgfx::vk::XRRequirementUnavailable& error) {
        expect(std::strstr(error.what(), diagnostic) != nullptr,
               "requirement rejection lost its diagnostic");
    } catch (const XRError&) {
        expect(false, "requirement rejection fabricated a native result");
    } catch (const std::exception&) {
        expect(false, "deterministic admission failure fell into generic retry handling");
    }
}

const auto instanceHandle = reinterpret_cast<XrInstance>(std::uintptr_t{1});
constexpr std::array extensions{
    XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME,
    "XR_FB_swapchain_update_state", "XR_FB_foveation",
    "XR_FB_foveation_configuration", "XR_FB_foveation_vulkan",
};

XRAPI_ATTR XrResult XRAPI_CALL createInstance(
    XrInstance, const XrVulkanInstanceCreateInfoKHR*, VkInstance* instance,
    VkResult* result) {
    ++fake.apiCalls;
    *instance = VK_NULL_HANDLE;
    *result = fake.driverResult;
    return fake.apiResult;
}

XRAPI_ATTR XrResult XRAPI_CALL createDevice(
    XrInstance, const XrVulkanDeviceCreateInfoKHR*, VkDevice* device,
    VkResult* result) {
    ++fake.apiCalls;
    *device = VK_NULL_HANDLE;
    *result = fake.driverResult;
    return fake.apiResult;
}

XRAPI_ATTR XrResult XRAPI_CALL requirements(
    XrInstance, XrSystemId, XrGraphicsRequirementsVulkanKHR* result) {
    ++fake.apiCalls;
    result->minApiVersionSupported = fake.minimumVulkan;
    result->maxApiVersionSupported = fake.testedVulkan;
    return fake.apiResult;
}

XRAPI_ATTR XrResult XRAPI_CALL physicalDevice(
    XrInstance, const XrVulkanGraphicsDeviceGetInfoKHR*, VkPhysicalDevice* device) {
    ++fake.apiCalls;
    *device = VK_NULL_HANDLE;
    return fake.apiResult;
}

void enumerationFailures() {
    for (const bool values : {false, true}) {
        fake = {};
        (values ? fake.valuesResult : fake.countResult) = XR_ERROR_VALIDATION_FAILURE;
        expectXr([] { XRContext context({}); }, XR_ERROR_VALIDATION_FAILURE,
                 values ? "xrEnumerateInstanceExtensionProperties(values)"
                        : "xrEnumerateInstanceExtensionProperties(count)");
        expect(fake.creates == 0 && fake.destroys == 0,
               "enumeration failure acquired an instance");
    }
}

void apiFailuresAndDriverResults() {
    fake = {};
    {
        XRContext context({});
        expect(context.isValid(), "fake bootstrap did not produce a live system");
        VkInstance instance = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        const VkInstanceCreateInfo instanceInfo{.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        const VkDeviceCreateInfo deviceInfo{.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};

        fake.procResult = XR_ERROR_VALIDATION_FAILURE;
        expectXr([&] { (void)context.createVulkanInstance(instanceInfo, instance); },
                 fake.procResult, "xrCreateVulkanInstanceKHR");
        expect(fake.apiCalls == 0, "failed proc lookup still invoked a native proc");
        fake.procResult = XR_SUCCESS;

        fake.apiResult = XR_ERROR_VALIDATION_FAILURE;
        fake.driverResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        expectXr([&] { (void)context.createVulkanInstance(instanceInfo, instance); },
                 fake.apiResult, "xrCreateVulkanInstanceKHR");
        expectXr([&] { (void)context.createVulkanDevice(VK_NULL_HANDLE, deviceInfo, device); },
                 fake.apiResult, "xrCreateVulkanDeviceKHR");
        expectXr([&] { context.validateVulkanApiVersion(VK_API_VERSION_1_3); },
                 fake.apiResult, "xrGetVulkanGraphicsRequirements2KHR");
        expectXr([&] { (void)context.getVulkanPhysicalDevice(VK_NULL_HANDLE); },
                 fake.apiResult, "xrGetVulkanGraphicsDevice2KHR");

        fake.apiResult = XR_ERROR_RUNTIME_FAILURE;
        expectXr([&] { (void)context.createVulkanDevice(VK_NULL_HANDLE, deviceInfo, device); },
                 fake.apiResult, "xrCreateVulkanDeviceKHR", true);

        fake.apiResult = XR_SUCCESS;
        for (const VkResult driver : {VK_ERROR_OUT_OF_HOST_MEMORY,
                                      VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_SUCCESS}) {
            fake.driverResult = driver;
            const VkResult instanceResult = context.createVulkanInstance(instanceInfo, instance);
            const VkResult deviceResult = context.createVulkanDevice(VK_NULL_HANDLE, deviceInfo, device);
            expect(instanceResult == driver && deviceResult == driver,
                   "XR success changed the Vulkan driver's result");
            if (driver == VK_ERROR_OUT_OF_HOST_MEMORY) {
                expect(static_cast<std::int32_t>(driver) ==
                           static_cast<std::int32_t>(XR_ERROR_VALIDATION_FAILURE),
                       "test no longer exercises overlapping result values");
                expect(mdojo::questReconstructionMayRetry(instanceResult) &&
                           !mdojo::questOpenXRReconstructionMayRetry(XR_ERROR_VALIDATION_FAILURE),
                       "overlapping XR/Vulkan values shared a retry policy");
            }
        }
        expect(fake.apiCalls == 11, "unexpected enable2/requirements/device call count");

        fake.missingProc = true;
        try {
            (void)context.createVulkanDevice(VK_NULL_HANDLE, deviceInfo, device);
            expect(false, "null proc after successful lookup was accepted");
        } catch (const XRError&) {
            expect(false, "null proc fabricated a failed native XR result");
        } catch (const std::runtime_error& error) {
            expect(std::strstr(error.what(), "missing OpenXR proc") != nullptr,
                   "null proc lost its contract diagnostic");
        }
        expect(fake.apiCalls == 11 && fake.destroys == 0,
               "method failure invoked a missing proc or destroyed its live owner");
    }
    expect(fake.creates == 1 && fake.destroys == 1 && fake.driverLookups == 0,
           "bootstrap leaked its owner or reached a Vulkan driver");
}

void existingOwnershipAndFallback() {
    // A failed create grants no ownership, even if the output was touched.
    fake = {};
    fake.createResult = XR_ERROR_INITIALIZATION_FAILED;
    { XRContext context({}); expect(!context.isValid(), "optional create failure became valid"); }
    expect(fake.creates == 1 && fake.destroys == 0,
           "failed instance creation caused an invalid destroy");

    fake = {};
    fake.systemResult = XR_ERROR_FORM_FACTOR_UNAVAILABLE;
    { XRContext context({}); expect(!context.isValid(), "optional system failure became valid"); }
    expect(fake.creates == 1 && fake.destroys == 1,
           "optional no-system instance was not destroyed exactly once");

    fake = {};
    fake.systemResult = XR_ERROR_FORM_FACTOR_UNAVAILABLE;
    try {
        XRContext context({.fragmentDensityBackend = mgfx::vk::FragmentDensityBackend::FragmentDensityMap});
        expect(false, "density bootstrap admitted a missing system");
    } catch (const mgfx::vk::FragmentDensityUnavailable& error) {
        expect(error.reason() == mgfx::vk::FragmentDensityUnavailableReason::XRSystemUnavailable &&
                   error.nativeResult() == XR_ERROR_FORM_FACTOR_UNAVAILABLE,
               "existing density failure type/result changed");
    }
    expect(fake.creates == 1 && fake.destroys == 1,
           "throwing constructor did not roll back exactly once");
}

void requiredBootstrap() {
    fake = {};
    fake.createResult = XR_ERROR_RUNTIME_FAILURE;
    expectXr([] { XRContext context({.required = true}); },
             fake.createResult, "xrCreateInstance", true);
    expect(fake.creates == 1 && fake.systems == 0 && fake.destroys == 0,
           "required instance failure acquired ownership or continued bootstrap");

    fake = {};
    fake.systemResult = XR_ERROR_VALIDATION_FAILURE;
    expectXr([] { XRContext context({.required = true}); },
             fake.systemResult, "xrGetSystem(HMD)");
    expect(fake.creates == 1 && fake.systems == 1 && fake.destroys == 1,
           "required system failure did not roll back exactly once");

    for (const bool required : {false, true}) {
        fake = {};
        fake.omitVulkanEnable2 = true;
        try {
            XRContext context({.required = required});
            expect(!required && !context.isValid(),
                   "missing extension admitted required XR or changed optional fallback");
        } catch (const mgfx::vk::XRRequirementUnavailable& error) {
            expect(required && std::strstr(error.what(), "XR_KHR_vulkan_enable2") != nullptr,
                   "capability failure lost its requirement diagnostic");
        } catch (const XRError&) {
            expect(false, "missing extension fabricated a failed native result");
        }
        expect(fake.creates == 0 && fake.systems == 0 && fake.apiCalls == 0 &&
                   fake.driverLookups == 0,
               "missing bootstrap extension reached native allocation");

        fake = {};
        {
            XRContext context({.required = required});
            expect(context.isValid(), "valid bootstrap rejected optional or required XR");
        }
        expect(fake.creates == 1 && fake.systems == 1 && fake.destroys == 1 &&
                   fake.apiCalls == 0 && fake.driverLookups == 0,
               "successful bootstrap changed native ownership");
    }

    for (const bool missingExtension : {false, true}) {
        fake = {};
        fake.omitVulkanEnable2 = missingExtension;
        fake.systemResult = XR_ERROR_FORM_FACTOR_UNAVAILABLE;
        try {
            XRContext context({
                .fragmentDensityBackend = mgfx::vk::FragmentDensityBackend::FragmentDensityMap,
                .required = true});
            expect(false, "required density bootstrap accepted missing support");
        } catch (const mgfx::vk::FragmentDensityUnavailable& error) {
            const auto expected = missingExtension
                ? mgfx::vk::FragmentDensityUnavailableReason::XRUnavailable
                : mgfx::vk::FragmentDensityUnavailableReason::XRSystemUnavailable;
            expect(error.reason() == expected &&
                       (missingExtension ? !error.nativeResult().has_value()
                                         : error.nativeResult() == fake.systemResult),
                   "required flag replaced existing density failure evidence");
        }
        expect(fake.destroys == (missingExtension ? 0 : 1),
               "required density failure changed rollback ownership");
    }
}

void deterministicAdmission() {
    fake = {};
    {
        XRContext context({.required = true});
        VkInstance instance = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        const VkInstanceCreateInfo instanceInfo{.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        const VkDeviceCreateInfo deviceInfo{.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        fake.missingProc = true;
        expectRequirement([&] { (void)context.createVulkanInstance(instanceInfo, instance); },
                          "xrCreateVulkanInstanceKHR");
        expectRequirement([&] { (void)context.createVulkanDevice(VK_NULL_HANDLE, deviceInfo, device); },
                          "xrCreateVulkanDeviceKHR");
        expectRequirement([&] { context.validateVulkanApiVersion(VK_API_VERSION_1_3); },
                          "xrGetVulkanGraphicsRequirements2KHR");
        expectRequirement([&] { (void)context.getVulkanPhysicalDevice(VK_NULL_HANDLE); },
                          "xrGetVulkanGraphicsDevice2KHR");
        expect(fake.apiCalls == 0 && fake.destroys == 0,
               "missing proc was invoked or destroyed the live bootstrap owner");

        fake.missingProc = false;
        fake.minimumVulkan = XR_MAKE_VERSION(1, 3, 0);
        expectRequirement([&] { context.validateVulkanApiVersion(VK_MAKE_API_VERSION(0, 1, 2, 99)); },
                          "below the OpenXR runtime minimum");
        expect(fake.apiCalls == 1 && fake.driverLookups == 0,
               "minimum-version rejection reached a Vulkan driver");

        // Equal minimum is admissible. Runtime maximum is tested coverage,
        // not an upper admission bound; Vulkan patch bits have a different ABI.
        context.validateVulkanApiVersion(VK_API_VERSION_1_3);
        expect(fake.apiCalls == 2, "equal minimum was not queried exactly once");
        fake.minimumVulkan = XR_MAKE_VERSION(1, 2, 0);
        fake.testedVulkan = XR_MAKE_VERSION(1, 2, 0);
        context.validateVulkanApiVersion(VK_MAKE_API_VERSION(0, 1, 3, 17));
        expect(fake.apiCalls == 3, "newer-than-tested Vulkan request was not admitted");

        fake.minimumVulkan = XR_MAKE_VERSION(2, 0, 0);
        fake.apiResult = XR_ERROR_RUNTIME_FAILURE;
        expectXr([&] { context.validateVulkanApiVersion(VK_API_VERSION_1_3); },
                 fake.apiResult, "xrGetVulkanGraphicsRequirements2KHR", true);
        expect(fake.apiCalls == 4 && fake.driverLookups == 0,
               "failed requirements query was repeated or reached a driver");
    }
    expect(fake.creates == 1 && fake.destroys == 1,
           "admission failures leaked or prematurely destroyed their owner");
}

} // namespace

extern "C" {

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(
    const char*, std::uint32_t capacity, std::uint32_t* count, XrExtensionProperties* values) {
    const std::size_t offset = fake.omitVulkanEnable2 ? 1 : 0;
    *count = static_cast<std::uint32_t>(extensions.size() - offset);
    if (capacity == 0) return fake.countResult;
    if (XR_FAILED(fake.valuesResult)) return fake.valuesResult;
    if (capacity < *count) return XR_ERROR_SIZE_INSUFFICIENT;
    for (std::size_t i = 0; i < *count; ++i) {
        std::snprintf(values[i].extensionName, XR_MAX_EXTENSION_NAME_SIZE, "%s", extensions[i + offset]);
        values[i].extensionVersion = 1;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo*, XrInstance* instance) {
    ++fake.creates;
    *instance = instanceHandle;
    return fake.createResult;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetSystem(XrInstance, const XrSystemGetInfo*, XrSystemId* system) {
    ++fake.systems;
    *system = XR_SUCCEEDED(fake.systemResult) ? XrSystemId{1} : XR_NULL_SYSTEM_ID;
    return fake.systemResult;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroyInstance(XrInstance instance) {
    expect(instance == instanceHandle, "destroy received an invalid instance");
    ++fake.destroys;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance, const char* name, PFN_xrVoidFunction* function) {
    *function = nullptr;
    if (XR_FAILED(fake.procResult)) return fake.procResult;
    if (fake.missingProc) return XR_SUCCESS;
    if (std::strcmp(name, "xrCreateVulkanInstanceKHR") == 0)
        *function = reinterpret_cast<PFN_xrVoidFunction>(createInstance);
    else if (std::strcmp(name, "xrCreateVulkanDeviceKHR") == 0)
        *function = reinterpret_cast<PFN_xrVoidFunction>(createDevice);
    else if (std::strcmp(name, "xrGetVulkanGraphicsRequirements2KHR") == 0)
        *function = reinterpret_cast<PFN_xrVoidFunction>(requirements);
    else if (std::strcmp(name, "xrGetVulkanGraphicsDevice2KHR") == 0)
        *function = reinterpret_cast<PFN_xrVoidFunction>(physicalDevice);
    else return XR_ERROR_FUNCTION_UNSUPPORTED;
    return XR_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char*) {
    ++fake.driverLookups;
    expect(false, "bootstrap attempted a real Vulkan proc lookup");
    return nullptr;
}

} // extern "C"

int main() {
    enumerationFailures();
    apiFailuresAndDriverResults();
    existingOwnershipAndFallback();
    requiredBootstrap();
    deterministicAdmission();
    std::printf("XR context bootstrap: %d checks, %d failures (fake APIs only)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
#else
// Compile this branch with the same production source and no OpenXR SDK.
int main() {
    using namespace mgfx::vk;
    XRContext optional({});
    if (optional.isValid()) return 1;
    int checks = 1;
    try {
        XRContext required({.required = true});
        return 1;
    } catch (const XRRequirementUnavailable&) {
        ++checks;
    }
    try {
        XRContext density({.fragmentDensityBackend = FragmentDensityBackend::FragmentDensityMap,
                           .required = true});
        return 1;
    } catch (const FragmentDensityUnavailable& error) {
        if (error.reason() != FragmentDensityUnavailableReason::XRUnavailable) return 1;
        ++checks;
    }
    std::printf("XR-disabled bootstrap: %d checks, 0 failures\n", checks);
    return 0;
}
#endif
