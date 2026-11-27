#include "CullingPass.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/ShaderReflect.h"
#include "mgfx/core/Log.h"

#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

namespace mgfx {

using CullingPushConstants = pbr::CullingPushConstants;

CullingPass::CullingPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc)
    : m_ctx(ctx), m_descAlloc(descAlloc) {
    if (!m_ctx || !m_descAlloc) {
        throw std::invalid_argument("CullingPass requires a context and descriptor allocator");
    }
}

CullingPass::~CullingPass() {
    cleanup();
}

void CullingPass::prepare(std::uint32_t framesInFlight) {
    constexpr auto kSetsPerFrame = PresentationResourceKey::kMaxViews * kCullModes;
    if (framesInFlight == 0 ||
        framesInFlight > std::numeric_limits<std::uint32_t>::max() / kSetsPerFrame) {
        throw std::invalid_argument("CullingPass: invalid frame-slot cardinality");
    }
    if (m_setLayout != VK_NULL_HANDLE) {
        throw std::logic_error("CullingPass: generation is already prepared");
    }
    try {
        auto dev = m_ctx->device().logical();
        vk::Pipeline::ComputeCreateInfo cci{};
        cci.computeShaderPath = "shaders/culling.comp.spv";
        // Allocate the reporting snapshot before native construction, and use the
        // very same create-info path for reflection and pipeline creation.
        std::string shaderPath = cci.computeShaderPath;

        // The plane array pushes this struct to 256B. Fail loudly on a device that
        // caps push constants below that (some AMD desktop parts report 128B)
        // rather than triggering validation errors at dispatch time.
        const std::uint32_t maxPush = m_ctx->device().properties().limits.maxPushConstantsSize;
        if (sizeof(CullingPushConstants) > maxPush) {
            mgfx::log::error("CULLING",
                             "push-constant block is %zu bytes but device max is %u; "
                             "move clipPlanes[6] to a UBO binding on this device.",
                             sizeof(CullingPushConstants), maxPush);
        }

        // Descriptor-set layout is derived from the compiled shader (culling.comp)
        // by reflection (#3-brief pilot), so it can't drift from the GLSL binding
        // declarations. All five bindings are statically used by the shader, so
        // glslc -O keeps them — a caveat to check per-pass when rolling this out
        // (reflection only sees bindings that survive optimization).
        const auto reflected = vk::reflectSetBindingsFromFile(
            m_ctx->resolveShaderPath(cci.computeShaderPath).string(),
            /*set*/ 0, VK_SHADER_STAGE_COMPUTE_BIT);

        // Cross-check against the former hand-written table while we gain
        // confidence in reflection. Once every migrated site is proven, the
        // expectation table goes away and reflection stands alone.
        static constexpr std::array<std::pair<std::uint32_t, VkDescriptorType>, 5> kExpected{{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
            {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
            {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER},
            {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
        }};
        bool matches = reflected.size() == kExpected.size();
        for (std::size_t i = 0; matches && i < kExpected.size(); ++i) {
            matches = reflected[i].binding == kExpected[i].first
                   && reflected[i].descriptorType == kExpected[i].second
                   && reflected[i].descriptorCount == 1u
                   && reflected[i].stageFlags == VK_SHADER_STAGE_COMPUTE_BIT;
        }
        if (!matches) {
            mgfx::log::error("CULLING",
                "reflected culling.comp layout (%zu bindings) diverges from the "
                "expected hand table — trusting reflection", reflected.size());
        }

        VkDescriptorSetLayoutCreateInfo lci{};
        lci.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lci.bindingCount = static_cast<std::uint32_t>(reflected.size());
        lci.pBindings    = reflected.data();
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(dev, &lci, nullptr, &layout) != VK_SUCCESS) {
            throw std::runtime_error("CullingPass: vkCreateDescriptorSetLayout (reflected) failed");
        }
        m_setLayout = layout;

        cci.pushConstantSize = sizeof(CullingPushConstants);
        cci.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.setLayouts = { m_setLayout };

        m_pipeline = std::make_unique<vk::Pipeline>(*m_ctx, cci);

        const std::uint32_t descriptorSetCount =
            descriptorSetCountForFrames(framesInFlight);
        m_descriptorSets.clear();
        m_descriptorSets.resize(descriptorSetCount);
        m_descriptorStates.assign(descriptorSetCount, DescriptorState{});
        for (auto& set : m_descriptorSets) {
            set = m_descAlloc->allocateOwned(m_setLayout);
        }
        m_framesInFlight = framesInFlight;
        m_shaderPath = std::move(shaderPath);
    } catch (...) {
        cleanup();
        throw;
    }
}

CommittedShaderArtifacts CullingPass::shaderArtifacts() const {
    CommittedShaderArtifacts result{};
    if (!m_shaderPath.empty()) {
        result.pipelineCount = 1;
        result.paths.push_back(m_shaderPath);
    }
    return result;
}

void CullingPass::cleanup() {
    auto dev = m_ctx->device().logical();
    // The pool is borrowed and survives this pass. Return each owned set while
    // its layout is still live; callers must first retire GPU use as before.
    m_descriptorSets.clear();
    m_pipeline.reset();
    if (m_setLayout) {
        vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
        m_setLayout = VK_NULL_HANDLE;
    }
    m_descriptorStates.clear();
    m_framesInFlight = 0;
    m_shaderPath.clear();
}

std::size_t CullingPass::setIndex(PresentationResourceKey key, std::uint32_t cullMode) const {
    if (cullMode >= kCullModes) {
        throw std::out_of_range("CullingPass: invalid culling mode");
    }
    return key.index(m_framesInFlight) * kCullModes + cullMode;
}

CullingPass::SetContents CullingPass::contentsFor(const CullingDispatchContext& dispatchCtx) {
    return {dispatchCtx.boundsBuffer, dispatchCtx.indirectBufferOut,
            dispatchCtx.indirectBufferIn, dispatchCtx.historyBuffer,
            dispatchCtx.historyOffset, dispatchCtx.historySize,
            dispatchCtx.hzbView, dispatchCtx.hzbSampler};
}

void CullingPass::beginFrame(std::uint32_t frameSlot) {
    const auto first = PresentationResourceKey{frameSlot, 0}.index(m_framesInFlight) * kCullModes;
    constexpr auto kSetsPerFrame = PresentationResourceKey::kMaxViews * kCullModes;
    for (std::size_t i = first; i < first + kSetsPerFrame; ++i) {
        // Keep last contents to suppress identical native writes, but require
        // this frame's declaration to explicitly admit every used dispatch.
        m_descriptorStates[i].prepared = false;
    }
}

void CullingPass::invalidateBindings() noexcept {
    for (auto& state : m_descriptorStates) state = DescriptorState{};
}

void CullingPass::validateDispatch(PresentationResourceKey key, const CullingDispatchContext& dispatchCtx) const {
    if (!m_cfg.enabled || dispatchCtx.drawCount == 0) return;
    const auto si = setIndex(key, dispatchCtx.cullMode);
    const auto& state = m_descriptorStates.at(si);
    (void)m_descriptorSets.at(si);
    const auto wanted = contentsFor(dispatchCtx);
    if (wanted.bounds == VK_NULL_HANDLE || wanted.out == VK_NULL_HANDLE ||
        wanted.in == VK_NULL_HANDLE || wanted.history == VK_NULL_HANDLE ||
        wanted.hzb == VK_NULL_HANDLE || wanted.sampler == VK_NULL_HANDLE) {
        throw std::invalid_argument("CullingPass: dispatch requires complete bindings");
    }
    if (state.prepared && state.contents != wanted) {
        throw std::logic_error("CullingPass: cannot change sealed frame/view/mode bindings");
    }
}

void CullingPass::prepareDispatch(PresentationResourceKey key, const CullingDispatchContext& dispatchCtx) {
    if (!m_cfg.enabled || dispatchCtx.drawCount == 0) return;
    validateDispatch(key, dispatchCtx);
    const auto si = setIndex(key, dispatchCtx.cullMode);
    auto& state = m_descriptorStates[si];
    const auto wanted = contentsFor(dispatchCtx);
    if (state.contents == wanted) {
        state.prepared = true;
        return;
    }

    auto dev = m_ctx->device().logical();
    VkDescriptorSet set = m_descriptorSets[si].get();

    VkDescriptorBufferInfo bInfo[3]{};
    bInfo[0].buffer = dispatchCtx.boundsBuffer;
    bInfo[0].range = VK_WHOLE_SIZE;
    bInfo[1].buffer = dispatchCtx.indirectBufferOut;
    bInfo[1].range = VK_WHOLE_SIZE;
    bInfo[2].buffer = dispatchCtx.indirectBufferIn;
    bInfo[2].range = VK_WHOLE_SIZE;
    
    VkDescriptorImageInfo imgInfo{};
    imgInfo.imageView = dispatchCtx.hzbView;
    imgInfo.sampler = dispatchCtx.hzbSampler;
    imgInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    
    VkDescriptorBufferInfo hInfo{};
    hInfo.buffer = dispatchCtx.historyBuffer;
    hInfo.offset = dispatchCtx.historyOffset;
    hInfo.range = dispatchCtx.historySize;

    VkWriteDescriptorSet w[5]{};
    for (int i = 0; i < 3; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bInfo[i];
    }

    w[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[3].dstSet = set;
    w[3].dstBinding = 3;
    w[3].descriptorCount = 1;
    w[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[3].pImageInfo = &imgInfo;

    w[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[4].dstSet = set;
    w[4].dstBinding = 4;
    w[4].descriptorCount = 1;
    w[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[4].pBufferInfo = &hInfo;

    vkUpdateDescriptorSets(dev, 5, w, 0, nullptr);
    state.contents = wanted;
    state.prepared = true;
}

void CullingPass::execute(VkCommandBuffer cmd, PresentationResourceKey key, const CullingDispatchContext& dispatchCtx) {
    if (!m_cfg.enabled || dispatchCtx.drawCount == 0) return;
    const auto si = setIndex(key, dispatchCtx.cullMode);
    const auto& state = m_descriptorStates[si];
    if (!state.prepared || state.contents != contentsFor(dispatchCtx)) {
        throw std::logic_error("CullingPass: dispatch bindings were not prepared for this frame");
    }

    const CullingPushConstants pc = pbr::packCullingPushConstants({
        .view = dispatchCtx.view,
        .proj = dispatchCtx.proj,
        .drawCount = dispatchCtx.drawCount,
        .outOffset = dispatchCtx.outOffset,
        .cullMode = dispatchCtx.cullMode,
        .historyBase = dispatchCtx.historyBase,
        .hzbWidth = dispatchCtx.hzbWidth,
        .hzbHeight = dispatchCtx.hzbHeight,
        .precomputedClipPlanes = dispatchCtx.hasPrecomputedClipPlanes
            ? dispatchCtx.clipPlanes.data()
            : nullptr,
    });

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->handle());
    const VkDescriptorSet set = m_descriptorSets[si].get();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->layout(), 0, 1,
                            &set, 0, nullptr);
    vkCmdPushConstants(cmd, m_pipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullingPushConstants), &pc);

    const std::uint32_t groupCount = pbr::computeCullingWorkgroupCount(dispatchCtx.drawCount);
    vkCmdDispatch(cmd, groupCount, 1, 1);
}

void CullingPass::prepare() {
    if (m_framesInFlight > 0) {
        prepare(m_framesInFlight);
    }
}

void CullingPass::execute(const vk::FrameContext& /*fc*/) {
}

void CullingPass::validate(std::vector<std::string>& failures) const {
    if (m_setLayout == VK_NULL_HANDLE) {
        failures.push_back("CullingPass: descriptor set layout is null");
    }
    if (!m_pipeline) {
        failures.push_back("CullingPass: pipeline is null");
    }
}

void CullingPass::execute(VkCommandBuffer cmd, std::uint32_t frameIndex, const CullingDispatchContext& dispatchCtx) {
    PresentationResourceKey key{frameIndex, dispatchCtx.viewSlot};
    prepareDispatch(key, dispatchCtx);
    execute(cmd, key, dispatchCtx);
}

void CullingPass::updateDescriptors(std::uint32_t frameIndex, const CullingDispatchContext& dispatchCtx) {
    PresentationResourceKey key{frameIndex, dispatchCtx.viewSlot};
    prepareDispatch(key, dispatchCtx);
}

void CullingPass::recordPhase(VkCommandBuffer cmd, std::uint32_t frameIndex, OpaqueDrawPhase phase, const CullingDispatchContext& dispatchCtx) {
    CullingDispatchContext ctx = dispatchCtx;
    ctx.cullMode = static_cast<std::uint32_t>(phase);
    execute(cmd, frameIndex, ctx);
}

void CullingPass::recordPhase(VkCommandBuffer cmd, PresentationResourceKey key, OpaqueDrawPhase phase, const CullingDispatchContext& dispatchCtx) {
    CullingDispatchContext ctx = dispatchCtx;
    ctx.cullMode = static_cast<std::uint32_t>(phase);
    execute(cmd, key, ctx);
}

} // namespace mgfx
