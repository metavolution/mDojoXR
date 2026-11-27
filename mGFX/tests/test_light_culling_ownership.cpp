// Exercise the production LightCullingPass and descriptor owner with native doubles.
#include "LightCullingPass.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

using namespace mgfx;

template<class T> T fake(std::uintptr_t n) { return reinterpret_cast<T>(n); }
template<class T> void moveAssign(T& destination, T& source) { destination = std::move(source); }

namespace {
enum class Failure { None, Layout, Pipeline, Buffer, Allocate, Upload };
Failure fail = Failure::None;
int after = 0;
std::uintptr_t nextHandle = 100;
bool orderingViolation = false;
std::size_t freedSets = 0;
std::map<VkDescriptorSetLayout, bool> layouts;
std::map<VkBuffer, VkDeviceSize> buffers;
std::map<VkPipeline, bool> pipelines;
struct SetState { VkDescriptorSetLayout layout; std::map<std::uint32_t, VkDescriptorBufferInfo> bindings; };
std::map<VkDescriptorSet, SetState> sets;
std::vector<std::uint32_t> updates;
std::size_t zeroUploads = 0;

bool inject(Failure kind) {
    if (fail != kind) return false;
    if (after-- > 0) return false;
    fail = Failure::None;
    return true;
}
void require(bool test, const char* what) {
    if (!test) throw std::runtime_error(what);
}
struct Trace {
    std::vector<int> calls;
    VkBuffer filled = VK_NULL_HANDLE;
    VkDescriptorSet bound = VK_NULL_HANDLE;
    VkDeviceSize offset = 0, size = 0;
    std::uint32_t fill = 1, x = 0, y = 0, z = 0;
    VkMemoryBarrier2 barrier{};
    std::array<std::byte, sizeof(LightCullingPushConstants)> push{};
};
Trace trace;
void clearTrace() { trace = {}; }
void setGoodLimits(vk::Context& ctx) {
    auto& l = ctx.dev.physicalProps.limits;
    l.maxStorageBufferRange = std::numeric_limits<std::uint32_t>::max();
    l.maxPushConstantsSize = 256;
    l.maxComputeWorkGroupInvocations = 1024;
    l.maxComputeWorkGroupSize[0] = l.maxComputeWorkGroupSize[1] = l.maxComputeWorkGroupSize[2] = 1024;
    l.maxComputeWorkGroupCount[0] = l.maxComputeWorkGroupCount[1] = l.maxComputeWorkGroupCount[2] = 65535;
}
struct Snapshot { std::size_t sets, buffers, pipelines, layouts; };
Snapshot snapshot() { return {sets.size(), buffers.size(), pipelines.size(), layouts.size()}; }
void sameLive(Snapshot a, const char* what) {
    const auto b = snapshot();
    require(a.sets == b.sets && a.buffers == b.buffers && a.pipelines == b.pipelines && a.layouts == b.layouts, what);
    require(!orderingViolation, "resource destroyed while a live descriptor references it");
}
template<class F> void mustThrow(F&& fn, const char* what) {
    bool threw = false;
    try { fn(); } catch (const std::exception&) { threw = true; }
    require(threw, what);
}
}

namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult, const char*, int) { throw std::runtime_error("fixture Vulkan failure"); }
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation location, bool)
    : m_ctx(&ctx), m_size(size), m_usage(usage), m_location(location) {
    if (inject(Failure::Buffer)) throw std::runtime_error("fixture buffer failure");
    m_buffer = fake<VkBuffer>(nextHandle++);
    buffers.emplace(m_buffer, size);
}
Buffer::~Buffer() {
    if (!m_buffer) return;
    for (const auto& [set, state] : sets) {
        (void)set;
        for (const auto& [binding, info] : state.bindings) {
            (void)binding;
            if (info.buffer == m_buffer) orderingViolation = true;
        }
    }
    buffers.erase(m_buffer);
}
void Buffer::uploadStaged(const void* data, VkDeviceSize size, VkDeviceSize offset) {
    if (inject(Failure::Upload)) throw std::runtime_error("fixture upload failure");
    require(offset == 0 && size == 64 && m_size == 64, "stub upload shape");
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (VkDeviceSize i = 0; i < size; ++i) require(bytes[i] == 0, "stub upload must be zeroed");
    ++zeroUploads;
}
Pipeline::Pipeline(Context& ctx, const ComputeCreateInfo& info) : m_ctx(&ctx) {
    if (inject(Failure::Pipeline)) throw std::runtime_error("fixture pipeline failure");
    require(info.computeShaderPath == "shaders/light_cull.comp.spv", "unexpected shader");
    require(info.pushConstantSize == sizeof(LightCullingPushConstants), "push ABI");
    require(info.setLayouts.size() == 1 && layouts.contains(info.setLayouts[0]), "pipeline layout");
    m_pipeline = fake<VkPipeline>(nextHandle++);
    m_pipelineLayout = fake<VkPipelineLayout>(nextHandle++);
    pipelines[m_pipeline] = true;
}
Pipeline::~Pipeline() { if (m_pipeline) pipelines.erase(m_pipeline); }
}

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo*, const VkAllocationCallbacks*, VkDescriptorPool* out) {
    *out = fake<VkDescriptorPool>(nextHandle++); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool, const VkAllocationCallbacks*) {
    if (!sets.empty()) orderingViolation = true;
}
VKAPI_ATTR VkResult VKAPI_CALL vkResetDescriptorPool(VkDevice, VkDescriptorPool, VkDescriptorPoolResetFlags) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorSetLayout* out) {
    if (inject(Failure::Layout)) { *out = fake<VkDescriptorSetLayout>(~std::uintptr_t{}); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    require(info->bindingCount == 3, "producer layout binding count");
    for (std::uint32_t i = 0; i < 3; ++i) {
        require(info->pBindings[i].binding == i && info->pBindings[i].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                "producer layout bindings");
    }
    *out = fake<VkDescriptorSetLayout>(nextHandle++); layouts[*out] = true; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout layout, const VkAllocationCallbacks*) {
    for (const auto& [set, state] : sets) { (void)set; if (state.layout == layout) orderingViolation = true; }
    if (layouts.erase(layout) != 1) orderingViolation = true;
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
    if (inject(Failure::Allocate)) return VK_ERROR_OUT_OF_POOL_MEMORY;
    require(info->descriptorSetCount == 1 && layouts.contains(info->pSetLayouts[0]), "set allocation layout");
    *out = fake<VkDescriptorSet>(nextHandle++);
    sets.emplace(*out, SetState{info->pSetLayouts[0], {}}); return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkFreeDescriptorSets(VkDevice, VkDescriptorPool, std::uint32_t count, const VkDescriptorSet* values) {
    for (std::uint32_t i = 0; i < count; ++i) {
        if (sets.erase(values[i]) != 1) orderingViolation = true;
        ++freedSets;
    }
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count, const VkWriteDescriptorSet* writes, std::uint32_t, const VkCopyDescriptorSet*) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& w = writes[i];
        require(w.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && w.descriptorCount == 1 && w.pBufferInfo, "descriptor write type");
        require(sets.contains(w.dstSet) && buffers.contains(w.pBufferInfo->buffer), "descriptor references live set and buffer");
        sets.at(w.dstSet).bindings[w.dstBinding] = *w.pBufferInfo;
        updates.push_back(w.dstBinding);
    }
}
VKAPI_ATTR void VKAPI_CALL vkCmdFillBuffer(VkCommandBuffer, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size, std::uint32_t data) {
    trace.calls.push_back(1); trace.filled = buffer; trace.offset = offset; trace.size = size; trace.fill = data;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* info) {
    trace.calls.push_back(2); require(info->memoryBarrierCount == 1, "fill barrier count"); trace.barrier = *info->pMemoryBarriers;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint point, VkPipeline pipeline) {
    trace.calls.push_back(3); require(point == VK_PIPELINE_BIND_POINT_COMPUTE && pipelines.contains(pipeline), "compute pipeline bind");
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint point, VkPipelineLayout, std::uint32_t first, std::uint32_t count, const VkDescriptorSet* values, std::uint32_t, const std::uint32_t*) {
    trace.calls.push_back(4); require(point == VK_PIPELINE_BIND_POINT_COMPUTE && first == 0 && count == 1 && sets.contains(*values), "producer set bind"); trace.bound = *values;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags stages, std::uint32_t offset, std::uint32_t size, const void* values) {
    trace.calls.push_back(5); require(stages == VK_SHADER_STAGE_COMPUTE_BIT && offset == 0 && size == trace.push.size(), "push constants ABI"); std::memcpy(trace.push.data(), values, size);
}
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    trace.calls.push_back(6); trace.x = x; trace.y = y; trace.z = z;
}
}

int main() try {
    static_assert(!std::is_copy_constructible_v<vk::OwnedDescriptorSet>);
    static_assert(std::is_nothrow_move_constructible_v<vk::OwnedDescriptorSet>);
    static_assert(std::is_nothrow_move_assignable_v<vk::OwnedDescriptorSet>);
    vk::Context ctx;
    setGoodLimits(ctx);
    {
        vk::DescriptorAllocator allocator(ctx, 64, {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 192}});
        vk::DescriptorSetLayoutBuilder builder;
        for (unsigned i = 0; i < 3; ++i) builder.addBinding(i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT);
        const auto unrelatedLayout = builder.build(ctx.device().logical());
        const auto unrelated = allocator.allocate(unrelatedLayout);
        const auto baselineFree = freedSets;
        {
            vk::OwnedDescriptorSet empty;
            require(!empty && empty.get() == VK_NULL_HANDLE, "empty owner");
            auto a = allocator.allocateOwned(unrelatedLayout);
            auto b = allocator.allocateOwned(unrelatedLayout);
            const auto first = a.get(), second = b.get();
            vk::OwnedDescriptorSet c(std::move(a));
            require(!a && c.get() == first, "move construction");
            moveAssign(c, c);
            require(c.get() == first, "self move");
            c = std::move(b);
            require(!b && c.get() == second && !sets.contains(first), "move assignment releases prior set");
            c.reset(); c.reset();
            require(!c && !sets.contains(second) && freedSets == baselineFree + 2, "reset exactly once");
            require(sets.contains(unrelated), "unrelated allocation survives");
        }
        VkDescriptorSet destructorSet = VK_NULL_HANDLE;
        {
            auto owner = allocator.allocateOwned(unrelatedLayout);
            destructorSet = owner.get();
        }
        require(!sets.contains(destructorSet) && freedSets == baselineFree + 3 && sets.contains(unrelated),
                "owner destructor frees exactly its own set");
        auto lights = std::make_unique<vk::Buffer>(ctx, 1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::BufferLocation::DeviceLocal);
        std::vector<std::unique_ptr<vk::Buffer>> lightSlots;
        lightSlots.push_back(std::move(lights));
        const auto lightHandle = lightSlots[0]->handle();
        const auto stable = snapshot();

        for (const auto mode : {Failure::Layout, Failure::Pipeline, Failure::Buffer, Failure::Allocate}) {
            for (const bool modern : {true, false}) {
                LightCullingPass pass(&ctx, &allocator);
                fail = mode; after = (mode == Failure::Buffer ? 2 : mode == Failure::Allocate ? 1 : 0);
                mustThrow([&] { if (modern) pass.prepare(1, lightSlots, true); else pass.prepare(1); }, "injected prepare must fail");
                sameLive(stable, "failed prepare leaked native ownership");
                pass.cleanup(); pass.cleanup();
                if (modern) pass.prepare(1, lightSlots, true); else pass.prepare(1);
                require(pass.isActive(), "retry after failed prepare");
                pass.cleanup(); pass.cleanup();
                sameLive(stable, "cleanup leaked or released unrelated allocations");
            }
        }
        {
            LightCullingPass pass(&ctx, &allocator);
            std::vector<std::unique_ptr<vk::Buffer>> noLights(1);
            ctx.dev.physicalProps.limits = {};
            ctx.dev.physicalProps.limits.maxStorageBufferRange = 63;
            mustThrow([&] { pass.prepare(1, noLights, false); }, "stub storage range must be admitted");
            sameLive(stable, "undersized stub limit allocated resources");
            ctx.dev.physicalProps.limits.maxStorageBufferRange = 64;
            mustThrow([&] { pass.prepare(1, std::span<const std::unique_ptr<vk::Buffer>>{}, false); },
                      "inactive input cardinality must match frame slots");
            sameLive(stable, "invalid inactive cardinality allocated resources");
            fail = Failure::Upload; after = 0;
            mustThrow([&] { pass.prepare(1, noLights, false); }, "stub upload failure must propagate");
            sameLive(stable, "stub upload failure leaked");
            const auto before = zeroUploads;
            pass.prepare(1, noLights, false);
            require(!pass.isActive() && zeroUploads == before + 1, "inactive must upload one zero stub");
            require(pass.clusterGridBuffer(0) == pass.clusterIndicesBuffer(0) && pass.clusterGridBuffer(0) != VK_NULL_HANDLE,
                    "inactive shared stub");
            require(pass.clusterGridRange() == 64 && pass.clusterIndicesRange() == 64, "inactive stub ranges");
            require(snapshot().buffers == stable.buffers + 1 && snapshot().sets == stable.sets &&
                    snapshot().pipelines == stable.pipelines && snapshot().layouts == stable.layouts,
                    "inactive allocates only the stub");
            pass.cleanup(); pass.cleanup();
            sameLive(stable, "inactive cleanup");
            setGoodLimits(ctx);
        }
        {
            LightCullingPass pass(&ctx, &allocator);
            pass.prepare(1);
            const auto oldGrid = pass.clusterGridBuffer(0), oldIndices = pass.clusterIndicesBuffer(0);
            const auto old = snapshot();
            fail = Failure::Allocate; after = 1;
            mustThrow([&] { pass.prepare(1); }, "failed legacy replacement");
            require(pass.isActive() && pass.clusterGridBuffer(0) == oldGrid && pass.clusterIndicesBuffer(0) == oldIndices,
                    "failed replacement must preserve live generation");
            sameLive(old, "failed replacement leaked");
            pass.prepare(1);
            require(pass.clusterGridBuffer(0) != oldGrid && pass.clusterIndicesBuffer(0) != oldIndices, "successful legacy replacement");
            pass.cleanup(); pass.cleanup(); sameLive(stable, "legacy replacement cleanup");
        }
        {
            LightCullingPass modern(&ctx, &allocator), legacy(&ctx, &allocator);
            updates.clear(); modern.prepare(1, lightSlots, true);
            require(updates.size() == 6, "modern seeds all bindings for both views");
            mustThrow([&] { modern.prepare(1, lightSlots, true); }, "modern repeated prepare rejected");
            updates.clear(); legacy.prepare(1);
            require(updates.size() == 4, "legacy seeds outputs only for both views");
            const auto command = fake<VkCommandBuffer>(1);
            const math::mat4 view(1.0f), projection(1.0f);
            updates.clear(); modern.beginFrame(0); modern.prepareDispatch({0, 0}, view, projection, {640, 480}, 0.1f, 100.0f);
            clearTrace(); modern.execute(command, PresentationResourceKey{0, 0});
            const auto modernTrace = trace;
            require(updates.empty(), "modern recording rewrote descriptors");
            require(modernTrace.filled == modern.clusterIndicesBuffer(0), "modern counter reset target");
            const auto modernBindings = sets.at(modernTrace.bound).bindings;
            auto otherLights = std::make_unique<vk::Buffer>(ctx, 1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::BufferLocation::DeviceLocal);
            updates.clear(); clearTrace();
            modern.execute(command, 0, lightHandle, view, projection, 640, 480, 0.1f, 100.0f);
            require(updates.empty() && trace.calls == modernTrace.calls, "sealed modern binding may reuse its light buffer");
            updates.clear(); clearTrace();
            mustThrow([&] { modern.execute(command, 0, otherLights->handle(), view, projection, 640, 480, 0.1f, 100.0f); },
                      "sealed modern binding must reject a different light buffer");
            require(updates.empty() && trace.calls.empty() && sets.at(modernTrace.bound).bindings.at(0).buffer == lightHandle,
                    "rejected sealed binding mutation touched native state");
            updates.clear(); clearTrace(); legacy.execute(command, 0, lightHandle, view, projection, 640, 480, 0.1f, 100.0f);
            const auto legacyTrace = trace;
            require(updates == std::vector<std::uint32_t>{0}, "legacy first record binds lights only");
            require(legacyTrace.filled == legacy.clusterIndicesBuffer(0), "legacy counter reset target");
            const auto legacyBindings = sets.at(legacyTrace.bound).bindings;
            for (const auto* state : {&modernBindings, &legacyBindings}) {
                require(state->size() == 3 && state->at(0).buffer == lightHandle, "bound light and outputs");
                require(state->at(1).buffer != VK_NULL_HANDLE && state->at(2).buffer != VK_NULL_HANDLE, "bound grid and indices");
            }
            require(modernBindings.at(1).buffer == modern.clusterGridBuffer(0) && modernBindings.at(2).buffer == modern.clusterIndicesBuffer(0), "modern lane binding");
            require(legacyBindings.at(1).buffer == legacy.clusterGridBuffer(0) && legacyBindings.at(2).buffer == legacy.clusterIndicesBuffer(0), "legacy lane binding");
            require(modernTrace.calls == std::vector<int>({1, 2, 3, 4, 5, 6}) && modernTrace.calls == legacyTrace.calls,
                    "record operation order");
            require(modernTrace.offset == 0 && modernTrace.size == sizeof(std::uint32_t) && modernTrace.fill == 0 &&
                    modernTrace.offset == legacyTrace.offset && modernTrace.size == legacyTrace.size && legacyTrace.fill == 0,
                    "counter clear parity");
            require(modernTrace.barrier.srcStageMask == legacyTrace.barrier.srcStageMask &&
                    modernTrace.barrier.srcAccessMask == legacyTrace.barrier.srcAccessMask &&
                    modernTrace.barrier.dstStageMask == legacyTrace.barrier.dstStageMask &&
                    modernTrace.barrier.dstAccessMask == legacyTrace.barrier.dstAccessMask &&
                    (modernTrace.barrier.srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT) &&
                    (modernTrace.barrier.dstStageMask & VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT), "fill barrier parity");
            require(modernTrace.push == legacyTrace.push && modernTrace.x == 1 && modernTrace.y == 1 &&
                    modernTrace.z == LightCullingPass::kGridZ && modernTrace.x == legacyTrace.x &&
                    modernTrace.y == legacyTrace.y && modernTrace.z == legacyTrace.z, "dispatch/push parity");
            updates.clear(); clearTrace(); legacy.execute(command, 0, lightHandle, view, projection, 640, 480, 0.1f, 100.0f);
            require(updates.empty(), "stable legacy binding rewrites descriptors");
            updates.clear(); clearTrace();
            legacy.execute(command, 0, otherLights->handle(), view, projection, 640, 480, 0.1f, 100.0f);
            require(updates == std::vector<std::uint32_t>{0} &&
                    sets.at(trace.bound).bindings.at(0).buffer == otherLights->handle(), "legacy changed lights binding");
            updates.clear(); clearTrace();
            legacy.execute(command, 0, otherLights->handle(), view, projection, 640, 480, 0.1f, 100.0f);
            require(updates.empty(), "legacy changed binding should be cached");
            modern.cleanup(); legacy.cleanup(); otherLights.reset();
            sameLive(stable, "recording owner cleanup");
        }
        lightSlots.clear();
        allocator.free(unrelated);
        vkDestroyDescriptorSetLayout(ctx.device().logical(), unrelatedLayout, nullptr);
        require(sets.empty() && buffers.empty() && pipelines.empty() && layouts.empty() && !orderingViolation, "final resource balance");
    }
    require(!orderingViolation, "pool destroyed with live allocations");
    std::puts("PASS: light culling ownership, rollback, inactive and recording parity");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1;
}
