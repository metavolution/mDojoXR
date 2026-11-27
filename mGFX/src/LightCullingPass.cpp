#include "LightCullingPass.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace mgfx {

LightCullingPass::LightCullingPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc)
    : m_ctx(ctx), m_descAlloc(descAlloc) {
    if (!m_ctx || !m_descAlloc) {
        throw std::invalid_argument("LightCullingPass: context and descriptor allocator are required");
    }
}

LightCullingPass::~LightCullingPass() = default;

std::uint32_t LightCullingPass::descriptorSetCountForFrames(std::uint32_t framesInFlight) {
    constexpr auto setsPerFrame = PresentationResourceKey::kMaxViews;
    // Also admit the three storage bindings per producer without 32-bit wrap.
    if (framesInFlight == 0 ||
        framesInFlight > std::numeric_limits<std::uint32_t>::max() /
                             (setsPerFrame * kProducerStorageBindings)) {
        throw std::invalid_argument("LightCullingPass: invalid frame-slot cardinality");
    }
    return framesInFlight * setsPerFrame;
}

// ---------------------------------------------------------------------------
// [EDUCATIONAL: Demand-Driven Clustered Light Culling & Sentinel Stub Discipline]
//
// Full 3D clustered light culling partitions each eye's view frustum into
// `16 x 9 x 24 = 3,456` logarithmic depth tiles (`kGridBytes = 27.6 KiB` and
// `kIndicesBytes = 1.77 MiB` per frame-view lane, or `7.19 MiB` across 2 frames
// x 2 stereo views) and runs `light_cull.comp` + `vkCmdFillBuffer` + barriers
// per eye every frame.
//
// However, in production Stage-1 (`Stable`) and Stage-2 (`AmbientProbe`
// diagnostics) mesh shading without `VolumetricFogPass`, no shader stage reads
// `clusterGrid` or `clusterIndices`. When `active == false`, `LightCullingPass`
// allocates a single 64-byte zero-initialized device-local stub buffer to keep
// `set = 0` descriptor bindings 3 and 4 Vulkan-valid while skipping pipeline
// compilation, `7.19 MiB` of VRAM allocation, and all per-eye compute dispatches.
// ---------------------------------------------------------------------------
LightCullingPass::Generation::~Generation() { reset(); }

void LightCullingPass::Generation::reset() noexcept {
    // Descriptor sets must be returned before the buffers and their layout.
    for (auto& lane : outputs) lane.producerSet.reset();
    outputs.clear();
    pipeline.reset();
    stubBuffer.reset();
    if (setLayout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(ctx->device().logical(), setLayout, nullptr);
        setLayout = VK_NULL_HANDLE;
    }
    framesInFlight = 0;
    active = false;
    mutableLightsBinding = false;
    shaderArtifacts.pipelineCount = 0;
    shaderArtifacts.paths.clear();
}

void LightCullingPass::Generation::swap(Generation& other) noexcept {
    using std::swap;
    swap(ctx, other.ctx);
    swap(setLayout, other.setLayout);
    swap(pipeline, other.pipeline);
    swap(stubBuffer, other.stubBuffer);
    swap(framesInFlight, other.framesInFlight);
    swap(active, other.active);
    swap(mutableLightsBinding, other.mutableLightsBinding);
    swap(shaderArtifacts, other.shaderArtifacts);
    outputs.swap(other.outputs);
}

LightCullingPass::Generation LightCullingPass::buildGeneration(
    std::uint32_t framesInFlight,
    std::span<const std::unique_ptr<vk::Buffer>> lightsBuffers,
    BuildMode mode) {
    if (framesInFlight == 0) {
        throw std::invalid_argument("LightCullingPass: invalid frame-slot cardinality");
    }
    // The inactive generation owns no per-view descriptor lanes.
    const auto laneCount = mode == BuildMode::Inactive
        ? 0U : descriptorSetCountForFrames(framesInFlight);
    if (mode != BuildMode::Legacy && lightsBuffers.size() != framesInFlight) {
        throw std::invalid_argument("LightCullingPass: input lights must match frame slots");
    }
    const auto& limits = m_ctx->device().properties().limits;
    if (mode == BuildMode::Inactive) {
        if (kStubBytes > limits.maxStorageBufferRange) {
            throw std::invalid_argument("LightCullingPass: stub exceeds device limits");
        }
        Generation candidate(m_ctx);
        static constexpr std::array<std::uint32_t, 16> kZeroStub{};
        candidate.stubBuffer = std::make_unique<vk::Buffer>(
            *m_ctx, kStubBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            vk::BufferLocation::DeviceLocal);
        candidate.stubBuffer->uploadStaged(kZeroStub.data(), kStubBytes);
        candidate.framesInFlight = framesInFlight;
        return candidate;
    }

    if (kGridBytes > limits.maxStorageBufferRange ||
        kIndicesBytes > limits.maxStorageBufferRange ||
        sizeof(DispatchConstants) > limits.maxPushConstantsSize ||
        kGridX * kGridY > limits.maxComputeWorkGroupInvocations ||
        kGridX > limits.maxComputeWorkGroupSize[0] ||
        kGridY > limits.maxComputeWorkGroupSize[1] ||
        limits.maxComputeWorkGroupSize[2] < 1 ||
        limits.maxComputeWorkGroupCount[0] < 1 ||
        limits.maxComputeWorkGroupCount[1] < 1 ||
        kGridZ > limits.maxComputeWorkGroupCount[2]) {
        throw std::invalid_argument("LightCullingPass: output or dispatch exceeds device limits");
    }
    if (mode == BuildMode::BoundLights) {
        for (const auto& lights : lightsBuffers) {
            if (!lights || lights->handle() == VK_NULL_HANDLE || lights->size() == 0 ||
                lights->size() > limits.maxStorageBufferRange) {
                throw std::invalid_argument("LightCullingPass: invalid generation lights buffer");
            }
        }
    }

    Generation candidate(m_ctx);
    const auto dev = m_ctx->device().logical();
    candidate.setLayout = vk::DescriptorSetLayoutBuilder()
        .addBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .build(dev);
    vk::Pipeline::ComputeCreateInfo cci{};
    cci.computeShaderPath = "shaders/light_cull.comp.spv";
    cci.pushConstantSize = sizeof(DispatchConstants);
    cci.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.setLayouts = {candidate.setLayout};
    candidate.shaderArtifacts.paths.push_back(cci.computeShaderPath);
    candidate.pipeline = std::make_unique<vk::Pipeline>(*m_ctx, cci);
    candidate.outputs.resize(laneCount);
    for (std::uint32_t frame = 0; frame < framesInFlight; ++frame) {
        for (std::uint32_t view = 0; view < PresentationResourceKey::kMaxViews; ++view) {
            auto& lane = candidate.outputs[PresentationResourceKey{frame, view}.index(framesInFlight)];
            lane.grid = std::make_unique<vk::Buffer>(*m_ctx, kGridBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::BufferLocation::DeviceLocal);
            lane.indices = std::make_unique<vk::Buffer>(*m_ctx, kIndicesBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                vk::BufferLocation::DeviceLocal);
            lane.producerSet = m_descAlloc->allocateOwned(candidate.setLayout);
            std::array<VkDescriptorBufferInfo, kProducerStorageBindings> infos{{
                {}, {lane.grid->handle(), 0, kGridBytes},
                {lane.indices->handle(), 0, kIndicesBytes},
            }};
            const std::uint32_t firstBinding = mode == BuildMode::BoundLights ? 0U : 1U;
            if (mode == BuildMode::BoundLights) {
                lane.lastLightsBuffer = lightsBuffers[frame]->handle();
                infos[0] = {lane.lastLightsBuffer, 0, lightsBuffers[frame]->size()};
            }
            std::array<VkWriteDescriptorSet, kProducerStorageBindings> writes{};
            for (std::uint32_t binding = firstBinding; binding < writes.size(); ++binding) {
                auto& write = writes[binding];
                write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.dstSet = lane.producerSet.get();
                write.dstBinding = binding;
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                write.pBufferInfo = &infos[binding];
            }
            vkUpdateDescriptorSets(dev, static_cast<std::uint32_t>(writes.size()) - firstBinding,
                                   writes.data() + firstBinding, 0, nullptr);
        }
    }
    candidate.framesInFlight = framesInFlight;
    candidate.active = true;
    candidate.shaderArtifacts.pipelineCount = 1;
    candidate.mutableLightsBinding = mode == BuildMode::Legacy;
    return candidate;
}

void LightCullingPass::prepare(
    std::uint32_t framesInFlight,
    std::span<const std::unique_ptr<vk::Buffer>> lightsBuffers,
    bool active) {
    if (m_generation.framesInFlight != 0) {
        throw std::logic_error("LightCullingPass: generation is already prepared");
    }
    auto candidate = buildGeneration(framesInFlight, lightsBuffers,
                                     active ? BuildMode::BoundLights : BuildMode::Inactive);
    m_generation.swap(candidate);
}

void LightCullingPass::prepare(std::uint32_t framesInFlight) {
    // Caller has retired the prior generation. Keep it intact until the
    // complete replacement has been built successfully.
    auto candidate = buildGeneration(framesInFlight, {}, BuildMode::Legacy);
    m_generation.swap(candidate);
}

void LightCullingPass::cleanup() {
    m_generation.reset();
}

VkBuffer LightCullingPass::clusterGridBuffer(PresentationResourceKey key) const {
    if (!m_generation.active) {
        (void)key.index(m_generation.framesInFlight);
        return m_generation.stubBuffer ? m_generation.stubBuffer->handle() : VK_NULL_HANDLE;
    }
    return m_generation.outputs.at(key.index(m_generation.framesInFlight)).grid->handle();
}

VkBuffer LightCullingPass::clusterIndicesBuffer(PresentationResourceKey key) const {
    if (!m_generation.active) {
        (void)key.index(m_generation.framesInFlight);
        return m_generation.stubBuffer ? m_generation.stubBuffer->handle() : VK_NULL_HANDLE;
    }
    return m_generation.outputs.at(key.index(m_generation.framesInFlight)).indices->handle();
}

void LightCullingPass::beginFrame(std::uint32_t frameSlot) {
    if (!m_generation.active) {
        (void)PresentationResourceKey{frameSlot, 0}.index(m_generation.framesInFlight);
        return;
    }
    const auto first = PresentationResourceKey{frameSlot, 0}.index(m_generation.framesInFlight);
    for (std::uint32_t view = 0; view < PresentationResourceKey::kMaxViews; ++view) {
        m_generation.outputs.at(first + view).prepared = false;
    }
}

void LightCullingPass::validateDispatch(PresentationResourceKey key, VkExtent2D extent) const {
    if (!m_generation.active) {
        (void)key.index(m_generation.framesInFlight);
        return;
    }
    const auto& lane = m_generation.outputs.at(key.index(m_generation.framesInFlight));
    if (lane.prepared) {
        throw std::logic_error("LightCullingPass: view dispatch is already prepared");
    }
    if (extent.width == 0 || extent.height == 0) {
        throw std::invalid_argument("LightCullingPass: dispatch requires nonzero extent");
    }
}

void LightCullingPass::prepareDispatch(PresentationResourceKey key,
                                      const math::mat4& view, const math::mat4& proj,
                                      VkExtent2D extent,
                                      float zNear, float zFar) {
    validateDispatch(key, extent);
    if (!m_generation.active) return;
    const auto depthMapping = pbr::makeClusterDepthMapping(zNear, zFar);
    if (!depthMapping) {
        throw std::invalid_argument(
            "LightCullingPass: camera clip range must satisfy 0 < zNear < zFar");
    }
    auto& lane = m_generation.outputs.at(key.index(m_generation.framesInFlight));
    lane.dispatch = pbr::packLightCullPushConstants(
        view, proj, extent.width, extent.height, zNear, zFar, kGridZ);
    lane.dispatch.zNear = zNear;
    lane.dispatch.zFar = zFar;
    lane.dispatch.scale = depthMapping->scale;
    lane.dispatch.bias = depthMapping->bias;
    lane.prepared = true;
}

void LightCullingPass::execute(VkCommandBuffer cmd, PresentationResourceKey key) const {
    if (!m_generation.active) {
        (void)key.index(m_generation.framesInFlight);
        return;
    }
    const auto& lane = m_generation.outputs.at(key.index(m_generation.framesInFlight));
    if (!lane.prepared) {
        throw std::logic_error("LightCullingPass: view dispatch was not prepared");
    }

    recordDispatch(cmd, lane, lane.dispatch);
}

void LightCullingPass::recordDispatch(VkCommandBuffer cmd, const OutputLane& lane,
                                      const DispatchConstants& constants) const {
    // Reset the global light-index counter (first uint of the indices
    // buffer). The shader must not do this itself: workgroups race.
    vkCmdFillBuffer(cmd, lane.indices->handle(), 0, sizeof(std::uint32_t), 0);
    VkMemoryBarrier2 fillBarrier{};
    fillBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    fillBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    fillBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    fillBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    fillBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    VkDependencyInfo fillDep{};
    fillDep.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    fillDep.memoryBarrierCount = 1;
    fillDep.pMemoryBarriers    = &fillBarrier;
    vkCmdPipelineBarrier2(cmd, &fillDep);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_generation.pipeline->handle());
    const auto producerSet = lane.producerSet.get();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_generation.pipeline->layout(), 0, 1, &producerSet, 0, nullptr);

    vkCmdPushConstants(cmd, m_generation.pipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(DispatchConstants), &constants);

    // One thread per (x,y) tile, depth is handled in Z
    vkCmdDispatch(cmd, 1, 1, kGridZ); // Local size is 16x9x1 so dispatching 1x1xZ launches exactly what we need
}

void LightCullingPass::execute(VkCommandBuffer cmd, std::uint32_t frameIndex,
                               VkBuffer lightsBuffer,
                               const math::mat4& view, const math::mat4& proj,
                               std::uint32_t width, std::uint32_t height,
                               float zNear, float zFar,
                               std::uint32_t viewSlot) {
    if (!lightsBuffer || !m_generation.active) return;
    if (frameIndex >= m_generation.framesInFlight ||
        viewSlot >= PresentationResourceKey::kMaxViews) {
        throw std::out_of_range("LightCullingPass: frame or view index exceeds prepared resources");
    }
    const std::size_t idx = key(frameIndex, viewSlot);
    if (idx >= m_generation.outputs.size()) {
        throw std::out_of_range("LightCullingPass: resource index exceeds prepared resources");
    }
    const auto depthMapping = pbr::makeClusterDepthMapping(zNear, zFar);
    if (!depthMapping) {
        throw std::invalid_argument(
            "LightCullingPass: camera clip range must satisfy 0 < zNear < zFar");
    }

    auto dev = m_ctx->device().logical();
    auto& lane = m_generation.outputs[idx];

    // Skip identical re-writes: contents are per-(frameIndex, viewSlot) constants,
    // and a redundant vkUpdateDescriptorSets invalidates command buffers that
    // still have this set bound. Bindings 1 and 2 were seeded in prepare().
    if (lane.lastLightsBuffer != lightsBuffer) {
        if (!m_generation.mutableLightsBinding) {
            throw std::logic_error(
                "LightCullingPass: generation lights binding is immutable");
        }
        VkDescriptorBufferInfo bInfo{};
        bInfo.buffer = lightsBuffer;
        bInfo.range  = VK_WHOLE_SIZE;

        VkWriteDescriptorSet w{};
        w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet          = lane.producerSet.get();
        w.dstBinding      = 0;
        w.descriptorCount = 1;
        w.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo     = &bInfo;
        vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
        lane.lastLightsBuffer = lightsBuffer;
    }

    LightCullingPushConstants pc = pbr::packLightCullPushConstants(
        view, proj, width, height, zNear, zFar, kGridZ);
    pc.zNear = zNear;
    pc.zFar = zFar;
    pc.scale = depthMapping->scale;
    pc.bias  = depthMapping->bias;

    recordDispatch(cmd, lane, pc);
}

} // namespace mgfx
