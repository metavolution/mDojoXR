#include "RayShadowLab.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Pipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace nature_ray_lab {
namespace {
constexpr VkDeviceSize kLabBackingLimit = 512ULL * 1024ULL * 1024ULL;
constexpr std::size_t kLabBufferLimit = 8;
void require(VkResult result, const char* operation) {
    if (result == VK_SUCCESS) return;
    if (result == VK_ERROR_DEVICE_LOST)
        throw FatalRayError(FatalRayFailure::DeviceLost, result);
    throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(result));
}
template<class T> T proc(VkDevice device, const char* name) {
    auto value = reinterpret_cast<T>(vkGetDeviceProcAddr(device, name));
    if (!value) throw std::runtime_error(std::string("missing enabled ray-query entry point: ") + name);
    return value;
}

struct NativeBuffer {
    mgfx::vk::Context& context;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    VkDeviceSize& budgetUsed;
    VkDeviceSize charged = 0;
    void* mapped = nullptr;
    NativeBuffer(mgfx::vk::Context& c, VkDeviceSize& budget, VkDeviceSize bytes, VkBufferUsageFlags usage,
                 VkMemoryPropertyFlags properties, bool deviceAddress) : context(c), size(bytes), budgetUsed(budget) {
        auto& device = context.device();
        try {
            VkBufferCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            info.size = bytes;
            info.usage = usage;
            info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            require(vkCreateBuffer(device.logical(), &info, nullptr, &buffer), "vkCreateBuffer");
            VkMemoryRequirements req{};
            vkGetBufferMemoryRequirements(device.logical(), buffer, &req);
            // The driver's requirements include padding; count every input,
            // output, AS backing and scratch allocation against one lab limit.
            if (!req.size || req.size < bytes || budgetUsed > kLabBackingLimit ||
                req.size > kLabBackingLimit - budgetUsed)
                throw std::runtime_error("ray shadow actual allocation budget exceeded");
            budgetUsed += req.size; charged = req.size;
            VkMemoryAllocateFlagsInfo flags{};
            flags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
            flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
            VkMemoryAllocateInfo allocation{};
            allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocation.pNext = deviceAddress ? &flags : nullptr;
            allocation.allocationSize = req.size;
            allocation.memoryTypeIndex = mgfx::vk::findMemoryType(device.memoryProps(), req.memoryTypeBits, properties);
            require(context.allocateMemory(&allocation, nullptr, &memory), "allocateMemory");
            require(vkBindBufferMemory(device.logical(), buffer, memory, 0), "vkBindBufferMemory");
            if ((properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0)
                require(vkMapMemory(device.logical(), memory, 0, bytes, 0, &mapped), "vkMapMemory");
        } catch (...) { cleanup(); throw; }
    }
    ~NativeBuffer() { cleanup(); }
    NativeBuffer(const NativeBuffer&) = delete;
    void cleanup() noexcept {
        auto device = context.device().logical();
        if (mapped) vkUnmapMemory(device, memory);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) context.freeMemory(memory);
        mapped = nullptr; buffer = VK_NULL_HANDLE; memory = VK_NULL_HANDLE;
        if (charged) { budgetUsed -= charged; charged = 0; }
    }
    VkDeviceAddress address() const {
        VkBufferDeviceAddressInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        info.buffer = buffer;
        const auto value = vkGetBufferDeviceAddress(context.device().logical(), &info);
        if (!value) throw std::runtime_error("device buffer address unavailable");
        return value;
    }
};

struct LabResources {
    mgfx::vk::Context& context;
    PFN_vkDestroyAccelerationStructureKHR destroyAS = nullptr;
    VkDeviceSize backingBytes = 0;
    std::vector<std::unique_ptr<NativeBuffer>> buffers;
    std::array<VkAccelerationStructureKHR, 2> structures{};
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    std::unique_ptr<mgfx::vk::Pipeline> pipeline;
    bool submitted = false, completed = false, abandon = false;
    explicit LabResources(mgfx::vk::Context& c) : context(c) { buffers.reserve(kLabBufferLimit); }
    ~LabResources() {
        auto device = context.device().logical();
        // No unsuccessful wait or device loss proves queue completion. Never
        // turn an unknown state into successful retirement by waiting here.
        if (submitted && !completed) abandon = true;
        if (abandon) {
            // Never free resources that might still be in flight. Device
            // containment must end the process without destroying this device.
            // These wrappers retain references and are deliberately never run.
            pipeline.release();
            for (auto& b : buffers) b.release();
            return;
        }
        pipeline.reset();
        if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
        if (layout) vkDestroyDescriptorSetLayout(device, layout, nullptr);
        if (destroyAS) for (auto as : structures) if (as) destroyAS(device, as, nullptr);
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (commandPool) vkDestroyCommandPool(device, commandPool, nullptr);
        buffers.clear();
    }
    NativeBuffer& make(VkDeviceSize size, VkBufferUsageFlags usage,
                       VkMemoryPropertyFlags properties, bool address) {
        if (buffers.size() >= kLabBufferLimit) throw std::runtime_error("ray shadow buffer count exceeded");
        buffers.push_back(std::make_unique<NativeBuffer>(context, backingBytes, size, usage, properties, address));
        return *buffers.back();
    }
};

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
             VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkMemoryBarrier2 memory{};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    memory.srcStageMask = srcStage; memory.srcAccessMask = srcAccess;
    memory.dstStageMask = dstStage; memory.dstAccessMask = dstAccess;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &dep);
}
VkDeviceAddress alignedAddress(NativeBuffer& buffer, VkDeviceSize alignment, VkDeviceSize required) {
    const VkDeviceAddress a = buffer.address();
    if (!alignment || a > std::numeric_limits<VkDeviceAddress>::max() - (alignment - 1))
        throw std::runtime_error("invalid acceleration scratch alignment");
    const auto aligned = ((a + alignment - 1) / alignment) * alignment;
    const auto offset = aligned - a;
    if (offset > buffer.size || required > buffer.size - offset ||
        required > std::numeric_limits<VkDeviceAddress>::max() - aligned)
        throw std::runtime_error("aligned scratch range exceeds buffer");
    return aligned;
}
}

ShadowResult trace(mgfx::vk::Context& context, std::span<const Position> positions,
                   std::span<const std::uint32_t> indices, GeometryFacts facts, ReceiverGrid grid) try {
    if (!context.device().rayQueryEnabled())
        throw std::runtime_error("ray query was not enabled: " + context.device().rayQueryStatusReason());
    if (validateGeometry(positions, indices, facts) != GeometryRejection::None)
        throw std::invalid_argument("ray shadow lab rejected geometry");
    const double length2 = double(grid.towardLight.x)*grid.towardLight.x +
        double(grid.towardLight.y)*grid.towardLight.y + double(grid.towardLight.z)*grid.towardLight.z;
    if (grid.width < 2 || grid.height < 2 || grid.width > 512 || grid.height > 512 ||
        !std::isfinite(grid.origin.x) || !std::isfinite(grid.origin.y) || !std::isfinite(grid.origin.z) ||
        !std::isfinite(grid.spacing) || grid.spacing <= 0 || !std::isfinite(grid.maxDistance) || grid.maxDistance <= .001f ||
        !std::isfinite(length2) || std::abs(length2 - 1.0) > 1e-4 ||
        std::abs(double(grid.origin.x)) + double(grid.width - 1) * grid.spacing > std::numeric_limits<float>::max() ||
        std::abs(double(grid.origin.z)) + double(grid.height - 1) * grid.spacing > std::numeric_limits<float>::max())
        throw std::invalid_argument("invalid bounded ray shadow receiver grid");
    auto device = context.device().logical();
    LabResources owner(context);
    const auto createAS = proc<PFN_vkCreateAccelerationStructureKHR>(device, "vkCreateAccelerationStructureKHR");
    owner.destroyAS = proc<PFN_vkDestroyAccelerationStructureKHR>(device, "vkDestroyAccelerationStructureKHR");
    const auto sizesAS = proc<PFN_vkGetAccelerationStructureBuildSizesKHR>(device, "vkGetAccelerationStructureBuildSizesKHR");
    const auto commandAS = proc<PFN_vkCmdBuildAccelerationStructuresKHR>(device, "vkCmdBuildAccelerationStructuresKHR");
    const auto addressAS = proc<PFN_vkGetAccelerationStructureDeviceAddressKHR>(device, "vkGetAccelerationStructureDeviceAddressKHR");

    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{};
    asProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props.pNext = &asProps;
    vkGetPhysicalDeviceProperties2(context.device().physical(), &props);
    const auto& limits = props.properties.limits;
    const auto outputBytes = VkDeviceSize(grid.width) * grid.height * sizeof(std::uint32_t);
    if (limits.maxComputeWorkGroupSize[0] < 8 || limits.maxComputeWorkGroupSize[1] < 8 ||
        limits.maxComputeWorkGroupInvocations < 64 || limits.maxComputeWorkGroupCount[0] < (grid.width + 7) / 8 ||
        limits.maxComputeWorkGroupCount[1] < (grid.height + 7) / 8 || limits.maxComputeWorkGroupCount[2] < 1 ||
        limits.maxPushConstantsSize < 48 || limits.maxStorageBufferRange < outputBytes ||
        asProps.maxPerStageDescriptorAccelerationStructures < 1 || asProps.maxDescriptorSetAccelerationStructures < 1)
        throw std::runtime_error("ray shadow shader exceeds device limits");
    const auto triangleCount = static_cast<std::uint32_t>(indices.size() / 3);
    if (triangleCount > asProps.maxPrimitiveCount || asProps.maxGeometryCount < 1 || asProps.maxInstanceCount < 1)
        throw std::runtime_error("ray shadow geometry exceeds device acceleration limits");
    std::uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(context.device().physical(), &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(context.device().physical(), &familyCount, families.data());
    const auto graphicsFamily = context.device().queueFamilies().graphics;
    if (graphicsFamily >= familyCount || (families[graphicsFamily].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0)
        throw std::runtime_error("ray shadow lab requires compute on the graphics queue");
    VkFormatProperties positionFormat{};
    vkGetPhysicalDeviceFormatProperties(context.device().physical(), VK_FORMAT_R32G32B32_SFLOAT, &positionFormat);
    if ((positionFormat.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR) == 0)
        throw std::runtime_error("ray shadow lab requires R32G32B32 acceleration input");
    constexpr VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    constexpr VkBufferUsageFlags buildInput = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    auto& vertices = owner.make(positions.size_bytes(), buildInput, host, true);
    auto& indexBuffer = owner.make(indices.size_bytes(), buildInput, host, true);
    if (vertices.address() % 4 != 0 || indexBuffer.address() % 4 != 0)
        throw std::runtime_error("unaligned triangle input address");
    std::memcpy(vertices.mapped, positions.data(), positions.size_bytes());
    std::memcpy(indexBuffer.mapped, indices.data(), indices.size_bytes());
    auto& instances = owner.make(sizeof(VkAccelerationStructureInstanceKHR), buildInput, host, true);
    if (instances.address() % 16 != 0) throw std::runtime_error("unaligned TLAS instance address");
    auto& output = owner.make(outputBytes,
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, host, false);

    VkAccelerationStructureGeometryKHR triangles{};
    triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    triangles.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    triangles.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& tri = triangles.geometry.triangles;
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = vertices.address();
    tri.vertexStride = sizeof(Position);
    tri.maxVertex = static_cast<std::uint32_t>(positions.size() - 1);
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = indexBuffer.address();
    VkAccelerationStructureBuildGeometryInfoKHR bottom{};
    bottom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    bottom.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bottom.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bottom.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bottom.geometryCount = 1; bottom.pGeometries = &triangles;
    VkAccelerationStructureBuildSizesInfoKHR bottomSizes{};
    bottomSizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    sizesAS(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bottom, &triangleCount, &bottomSizes);

    VkAccelerationStructureGeometryKHR instanceGeometry{};
    instanceGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    instanceGeometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    instanceGeometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    instanceGeometry.geometry.instances.data.deviceAddress = instances.address();
    VkAccelerationStructureBuildGeometryInfoKHR top{};
    top.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    top.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    top.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    top.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    top.geometryCount = 1; top.pGeometries = &instanceGeometry;
    const std::uint32_t instanceCount = 1;
    VkAccelerationStructureBuildSizesInfoKHR topSizes{};
    topSizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    sizesAS(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &top, &instanceCount, &topSizes);
    const VkDeviceSize align = asProps.minAccelerationStructureScratchOffsetAlignment;
    if (!align || align > kLabBackingLimit) throw std::runtime_error("invalid ray shadow scratch alignment");
    const std::array<VkDeviceSize, 4> costs{bottomSizes.accelerationStructureSize, topSizes.accelerationStructureSize,
        bottomSizes.buildScratchSize, topSizes.buildScratchSize};
    VkDeviceSize sum = owner.backingBytes;
    for (auto n : costs) {
        if (!n || sum > kLabBackingLimit || n > kLabBackingLimit - sum)
            throw std::runtime_error("ray shadow allocation budget exceeded");
        sum += n;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (align - 1 > kLabBackingLimit - sum)
            throw std::runtime_error("ray shadow scratch alignment exceeds allocation budget");
        sum += align - 1;
    }
    constexpr VkBufferUsageFlags asStorage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    auto& bottomStorage = owner.make(bottomSizes.accelerationStructureSize, asStorage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true);
    auto& topStorage = owner.make(topSizes.accelerationStructureSize, asStorage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true);
    auto& bottomScratch = owner.make(bottomSizes.buildScratchSize + align - 1,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true);
    auto& topScratch = owner.make(topSizes.buildScratchSize + align - 1,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true);
    VkAccelerationStructureCreateInfoKHR create{};
    create.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    create.buffer = bottomStorage.buffer; create.size = bottomSizes.accelerationStructureSize;
    create.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    require(createAS(device, &create, nullptr, &owner.structures[0]), "create BLAS");
    create.buffer = topStorage.buffer; create.size = topSizes.accelerationStructureSize;
    create.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    require(createAS(device, &create, nullptr, &owner.structures[1]), "create TLAS");
    VkAccelerationStructureDeviceAddressInfoKHR asAddress{};
    asAddress.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    asAddress.accelerationStructure = owner.structures[0];
    const auto blasAddress = addressAS(device, &asAddress);
    if (!blasAddress) throw std::runtime_error("BLAS address unavailable");
    VkAccelerationStructureInstanceKHR instance{};
    instance.transform.matrix[0][0] = instance.transform.matrix[1][1] = instance.transform.matrix[2][2] = 1;
    instance.mask = 0xff;
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = blasAddress;
    std::memcpy(instances.mapped, &instance, sizeof(instance));
    bottom.dstAccelerationStructure = owner.structures[0];
    bottom.scratchData.deviceAddress = alignedAddress(bottomScratch, align, bottomSizes.buildScratchSize);
    top.dstAccelerationStructure = owner.structures[1];
    top.scratchData.deviceAddress = alignedAddress(topScratch, align, topSizes.buildScratchSize);

    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{};
    li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    li.bindingCount = 2; li.pBindings = bindings.data();
    require(vkCreateDescriptorSetLayout(device, &li, nullptr, &owner.layout), "create ray descriptor layout");
    const std::array<VkDescriptorPoolSize, 2> poolSizes{{
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}};
    VkDescriptorPoolCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pi.maxSets = 1; pi.poolSizeCount = 2; pi.pPoolSizes = poolSizes.data();
    require(vkCreateDescriptorPool(device, &pi, nullptr, &owner.descriptorPool), "create ray descriptor pool");
    VkDescriptorSetAllocateInfo di{};
    di.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    di.descriptorPool = owner.descriptorPool; di.descriptorSetCount = 1; di.pSetLayouts = &owner.layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    require(vkAllocateDescriptorSets(device, &di, &set), "allocate ray descriptor set");
    VkWriteDescriptorSetAccelerationStructureKHR asWrite{};
    asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    asWrite.accelerationStructureCount = 1; asWrite.pAccelerationStructures = &owner.structures[1];
    VkDescriptorBufferInfo outputInfo{output.buffer, 0, output.size};
    std::array<VkWriteDescriptorSet, 2> writes{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].pNext = &asWrite; writes[0].dstSet = set; writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = set; writes[1].dstBinding = 1; writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[1].pBufferInfo = &outputInfo;
    vkUpdateDescriptorSets(device, 2, writes.data(), 0, nullptr);
    mgfx::vk::Pipeline::ComputeCreateInfo pipelineInfo{};
    pipelineInfo.computeShaderPath = "shaders/nature_ray_shadow_lab.comp.spv";
    pipelineInfo.setLayouts = {owner.layout}; pipelineInfo.pushConstantSize = 48;
    owner.pipeline = std::make_unique<mgfx::vk::Pipeline>(context, pipelineInfo);

    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.queueFamilyIndex = context.device().queueFamilies().graphics;
    require(vkCreateCommandPool(device, &pool, nullptr, &owner.commandPool), "create ray command pool");
    VkCommandBufferAllocateInfo ca{};
    ca.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ca.commandPool = owner.commandPool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    require(vkAllocateCommandBuffers(device, &ca, &cmd), "allocate ray command buffer");
    VkFenceCreateInfo fi{}; fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    require(vkCreateFence(device, &fi, nullptr, &owner.fence), "create ray fence");
    VkCommandBufferBeginInfo begin{}; begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    require(vkBeginCommandBuffer(cmd, &begin), "begin ray command buffer");
    barrier(cmd, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT);
    VkAccelerationStructureBuildRangeInfoKHR bottomRange{}; bottomRange.primitiveCount = triangleCount;
    const VkAccelerationStructureBuildRangeInfoKHR* bottomRangePtr = &bottomRange;
    commandAS(cmd, 1, &bottom, &bottomRangePtr);
    barrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    VkAccelerationStructureBuildRangeInfoKHR topRange{}; topRange.primitiveCount = 1;
    const VkAccelerationStructureBuildRangeInfoKHR* topRangePtr = &topRange;
    commandAS(cmd, 1, &top, &topRangePtr);
    barrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    struct Push { float origin[4]; float light[4]; std::uint32_t grid[4]; };
    static_assert(sizeof(Push) == 48);
    const Push push{{grid.origin.x, grid.origin.y, grid.origin.z, grid.spacing},
                    {grid.towardLight.x, grid.towardLight.y, grid.towardLight.z, grid.maxDistance},
                    {grid.width, grid.height, 0, 0}};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, owner.pipeline->handle());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, owner.pipeline->layout(), 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, owner.pipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (grid.width + 7) / 8, (grid.height + 7) / 8, 1);
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    require(vkEndCommandBuffer(cmd), "end ray command buffer");
    VkSubmitInfo submit{}; submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    const VkResult submission = vkQueueSubmit(context.device().graphicsQueue(), 1, &submit, owner.fence);
    if (submission != VK_SUCCESS) {
        // Do not infer that a failed queue call left every native object unused.
        owner.abandon = true;
        throw FatalRayError(submission == VK_ERROR_DEVICE_LOST ? FatalRayFailure::DeviceLost : FatalRayFailure::SubmissionUnsettled,
            submission);
    }
    owner.submitted = true;
    constexpr std::uint64_t timeoutNs = 30ULL * 1000 * 1000 * 1000;
    const VkResult waited = vkWaitForFences(device, 1, &owner.fence, VK_TRUE, timeoutNs);
    if (waited != VK_SUCCESS) {
        owner.abandon = true;
        throw FatalRayError(waited == VK_ERROR_DEVICE_LOST ? FatalRayFailure::DeviceLost : FatalRayFailure::SubmissionUnsettled,
            waited);
    }
    owner.completed = true;

    ShadowResult result;
    const auto count = std::size_t(grid.width) * grid.height;
    const auto* values = static_cast<const std::uint32_t*>(output.mapped);
    result.visibility.assign(values, values + count);
    if (std::any_of(result.visibility.begin(), result.visibility.end(), [](auto v) { return v > 1; }))
        throw std::runtime_error("ray shadow output contains an invalid visibility value");
    for (std::uint32_t y = 0; y < grid.height; y += std::max(1U, grid.height / 16))
        for (std::uint32_t x = 0; x < grid.width; x += std::max(1U, grid.width / 16)) {
            const Position origin{grid.origin.x + x*grid.spacing, grid.origin.y, grid.origin.z + y*grid.spacing};
            const auto expected = referenceVisibility(positions, indices, origin, grid.towardLight, .001, grid.maxDistance);
            if (expected == ReferenceVisibility::AmbiguousEdge) { ++result.ambiguousSamples; continue; }
            const bool visible = expected == ReferenceVisibility::Lit;
            ++result.checkedSamples;
            if (visible) ++result.litSamples; else ++result.shadowSamples;
            if (values[std::size_t(y)*grid.width+x] == (visible ? 1U : 0U)) ++result.matchingSamples;
        }
    if (result.checkedSamples != result.matchingSamples || !result.litSamples || !result.shadowSamples)
        throw std::runtime_error("ray shadow GPU/CPU sample comparison failed or lacked lit/shadow coverage");
    return result;
} catch (const mgfx::vk::VulkanError& error) {
    // mGFX helpers (notably compute-pipeline construction) preserve VkResult.
    // A lost device is never an ordinary unsupported-feature refusal.
    if (error.result() == VK_ERROR_DEVICE_LOST)
        throw FatalRayError(FatalRayFailure::DeviceLost, error.result());
    throw;
}
} // namespace nature_ray_lab
