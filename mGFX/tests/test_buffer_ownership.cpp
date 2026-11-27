#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "check failed line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)
namespace {
enum class Fail { None, Create, Select, Allocate, Bind, Map } fail;
std::uintptr_t serial = 10;
std::map<VkBuffer, VkDeviceMemory> buffers;
std::map<VkDeviceMemory, bool> memories;
std::vector<std::string> cleanup;
int exports = 0;
unsigned char pixels[16];
template<class T> T handle() { return reinterpret_cast<T>(++serial); }
void empty() { CHECK(buffers.empty()); CHECK(memories.empty()); }
}
namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult, const char*, int) { throw std::runtime_error("injected Vulkan failure"); }
}
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice, const VkBufferCreateInfo*, const VkAllocationCallbacks*, VkBuffer* out) {
    *out = handle<VkBuffer>(); // Failed outputs must not be adopted.
    if (fail == Fail::Create) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    buffers[*out] = VK_NULL_HANDLE; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice, VkBuffer, VkMemoryRequirements* out) {
    *out = {16, 1, fail == Fail::Select ? 0u : 1u};
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* out) {
    *out = handle<VkDeviceMemory>();
    if (fail == Fail::Allocate) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    memories[*out] = false; return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice, VkBuffer b, VkDeviceMemory m, VkDeviceSize) {
    if (fail == Fail::Bind) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    buffers.at(b) = m; return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice, VkDeviceMemory m, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void** out) {
    *out = pixels;
    if (fail == Fail::Map) return VK_ERROR_MEMORY_MAP_FAILED;
    memories.at(m) = true; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice, VkDeviceMemory m) {
    CHECK(memories.at(m)); memories.at(m) = false; cleanup.push_back("unmap");
}
VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer b, const VkAllocationCallbacks*) {
    CHECK(buffers.erase(b) == 1); cleanup.push_back("buffer");
}
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory m, const VkAllocationCallbacks*) {
    for (const auto& [b, bound] : buffers) { (void)b; CHECK(bound != m); }
    CHECK(!memories.at(m)); CHECK(memories.erase(m) == 1); cleanup.push_back("memory");
}
VKAPI_ATTR VkResult VKAPI_CALL fakeExport(VkDevice, const VkMemoryGetFdInfoKHR* info, int* fd) {
    CHECK(memories.count(info->memory) == 1); ++exports; *fd = 42; return VK_SUCCESS;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char*) {
    return reinterpret_cast<PFN_vkVoidFunction>(fakeExport);
}
}
int main() {
    using namespace mgfx::vk;
    Context ctx;
    ctx.dev.props.memoryTypeCount = 1;
    ctx.dev.props.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
        | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    for (auto stage : {Fail::Create, Fail::Select, Fail::Allocate, Fail::Bind, Fail::Map}) {
        fail = stage; cleanup.clear(); bool threw = false;
        try { Buffer b(ctx, 16, 0, BufferLocation::HostVisible); }
        catch (const std::runtime_error&) { threw = true; }
        CHECK(threw); empty();
        const std::vector<std::string> expected = stage == Fail::Create ? std::vector<std::string>{}
            : (stage == Fail::Select || stage == Fail::Allocate) ? std::vector<std::string>{"buffer"}
            : std::vector<std::string>{"buffer", "memory"};
        CHECK(cleanup == expected);
    }
    fail = Fail::None;
    for (bool exportable : {false, true}) {
        cleanup.clear();
        {
            Buffer a(ctx, 16, 0, BufferLocation::HostVisible, exportable);
            auto original = a.handle(); CHECK(cleanup.empty());
            Buffer b(std::move(a));
            CHECK(b.handle() == original); CHECK(a.handle() == VK_NULL_HANDLE);
            CHECK(b.exportFd() == (exportable ? 42 : -1));
            auto calls = exports; CHECK(a.exportFd() == -1); CHECK(exports == calls);
            b.write("abc", 4); CHECK(pixels[0] == 'a');
        }
        empty(); CHECK((cleanup == std::vector<std::string>{"unmap", "buffer", "memory"}));
        for (bool destinationExportable : {false, true}) {
            {
                Buffer source(ctx, 16, 0, BufferLocation::DeviceLocal, exportable);
                Buffer dest(ctx, 16, 0, BufferLocation::HostVisible, destinationExportable);
                auto original = source.handle(); cleanup.clear();
                dest = std::move(source);
                CHECK((cleanup == std::vector<std::string>{"unmap", "buffer", "memory"}));
                CHECK(dest.handle() == original); CHECK(dest.exportFd() == (exportable ? 42 : -1));
                auto calls = exports; CHECK(source.exportFd() == -1); CHECK(exports == calls);
                Buffer& alias = dest; dest = std::move(alias);
                CHECK(dest.handle() == original); CHECK(dest.exportFd() == (exportable ? 42 : -1));
            }
            empty();
        }
    }
    ctx.dev.external = false;
    bool rejected = false;
    try { Buffer b(ctx, 16, 0, BufferLocation::DeviceLocal, true); }
    catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected); empty();
    std::puts("Buffer ownership checks passed");
}
