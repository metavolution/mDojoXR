// src/PostProcessPass.cpp
#include "PostProcessPass.h"
#include "mgfx/PostProcessShaderRecipe.h"
#include "TextPass.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/pbr/Tonemap.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/FrameLoop.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <type_traits>

namespace mgfx {

namespace {

static_assert(sizeof(VkBool32) == sizeof(std::uint32_t));
// The dedicated resolve shader consumes this settings prefix without declaring
// the rest of the post stack. Keep the CPU producer's offsets explicit.
static_assert(offsetof(pbr::PostProcessSettingsUBO, fxaaStrength) == 16);
static_assert(offsetof(pbr::PostProcessSettingsUBO, fxaaSubpix) == 28);
static_assert(kPostEffectSpecializationCount ==
              RenderPostFragmentSpecializationObservation::kEffectCount,
              "post effect catalog and specialization observation must agree");
constexpr std::array<VkSpecializationMapEntry, kPostSpecializationCount>
makePostSpecEntries() noexcept {
    std::array<VkSpecializationMapEntry, kPostSpecializationCount> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i) {
        entries[i] = {static_cast<std::uint32_t>(i),
                      static_cast<std::uint32_t>(i * sizeof(std::uint32_t)),
                      sizeof(std::uint32_t)};
    }
    return entries;
}
constexpr auto kPostSpecEntries = makePostSpecEntries();
#if defined(__ANDROID__)
constexpr bool kAndroidBuild = true;
#else
constexpr bool kAndroidBuild = false;
#endif

} // namespace

PostProcessPass::PostProcessPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, std::uint32_t framesInFlight, VkFormat colorFormat, const RenderQuality& quality)
    : m_ctx(ctx), m_descAlloc(descAlloc), m_framesInFlight(framesInFlight), m_colorFormat(colorFormat),
      m_quality(quality), m_usesLeanShader(postProcessUsesLeanShader(m_quality, kAndroidBuild)) {
    if (!m_ctx || !m_descAlloc || m_framesInFlight == 0 ||
        m_colorFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument("PostProcessPass requires a complete generation contract");
    }
    m_quality.validateProductionPolicy();
}

PostProcessPass::~PostProcessPass() {
    cleanup();
}

PostProcessPass::DescriptorLayoutOwner::~DescriptorLayoutOwner() {
    if (handle) vkDestroyDescriptorSetLayout(device, handle, nullptr);
}

PostProcessPass::PipelineSlot PostProcessPass::buildPostPipeline(
        VkFormat colorFormat, PostStage stage) const {
    const auto values = makePostSpecializationValues(
        m_quality, stage != PostStage::Compose && vk::requiresSoftwareSrgbEncode(colorFormat), stage);
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = static_cast<std::uint32_t>(kPostSpecEntries.size());
    specInfo.pMapEntries = kPostSpecEntries.data();
    specInfo.dataSize = sizeof(values);
    specInfo.pData = values.data();

    vk::Pipeline::CreateInfo pci{};
    const auto recipe = postProcessShaderRecipe(m_quality, stage, kAndroidBuild);
    pci.vertexShaderPath = recipe.vertexShaderPath;
    // A distinct module makes bindings6/8 the resolve's complete static use.
    // Specialization alone cannot validate unwritten scene descriptors.
    pci.fragmentShaderPath = recipe.fragmentShaderPath;
    pci.colorFormat = colorFormat;
    pci.depthFormat = VK_FORMAT_UNDEFINED;
    pci.depthTest = false;
    pci.cullMode = VK_CULL_MODE_NONE;
    pci.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    pci.vertexInput = vk::noVertexInput();
    pci.pushConstantSize = sizeof(pbr::PostProcessPushConstantBlock);
    pci.pushConstantStages = VK_SHADER_STAGE_FRAGMENT_BIT;
    pci.setLayouts = {setLayout()};
    pci.sharedLayout = m_pipelineLayout;
    pci.fragmentSpecializationInfo = &specInfo;
    pci.retainShaderContentIdentity = true;
    // Snapshot the exact logical paths passed to native construction. Stage
    // these together with the pipeline and specialization until publication.
    PipelineSlot slot{};
    slot.shaderPaths = {pci.vertexShaderPath, pci.fragmentShaderPath};
    slot.pipeline = std::make_unique<vk::Pipeline>(*m_ctx, pci);
    RenderPostFragmentSpecializationObservation observed{};
    for (std::uint32_t id = 0; id < 64U; ++id)
        if (values[id]) observed.enabledEffects0To63 |= std::uint64_t{1} << id;
    for (std::uint32_t id = 64U; id < 68U; ++id)
        if (values[id]) observed.enabledEffects64To67 |= static_cast<std::uint8_t>(1U << (id - 64U));
    observed.softwareSrgbEncode = values[68] != 0;
    observed.postStage = static_cast<std::uint32_t>(stage);
    observed.known = true;
    slot.specialization = observed;
    return slot;
}

void PostProcessPass::prepare() {
    if (m_descriptorLayout || m_post.pipeline)
        throw std::logic_error("PostProcessPass is already prepared; use prepareColorFormat");
    try {
        auto layout = std::make_unique<DescriptorLayoutOwner>();
        layout->device = m_ctx->device().logical();
        layout->handle = vk::DescriptorSetLayoutBuilder()
            .addBinding(pbr::kPostHdrBinding,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostBloomBinding,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostDepthBinding,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostNormalBinding,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostViewBinding,
                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostExposureBinding,
                        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostSettingsBinding,
                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostAtmosphereBinding,
                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostComposedBinding,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPostFroxelFogBinding,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(layout->device);
        m_descriptorLayout = std::move(layout);
        if (m_ctx->device().logical() != VK_NULL_HANDLE) {
            const std::array<VkDescriptorSetLayout, 1> setLayouts = {setLayout()};
            m_pipelineLayout = vk::createPipelineLayout(
                m_ctx->device().logical(), setLayouts,
                sizeof(pbr::PostProcessPushConstantBlock), VK_SHADER_STAGE_FRAGMENT_BIT);
        }
        for (const auto& recipe : postProcessShaderRecipes(m_quality, kAndroidBuild)) {
            switch (recipe.stage) {
            case PostStage::Direct:
                m_post = buildPostPipeline(m_colorFormat, recipe.stage);
                break;
            case PostStage::Compose: {
                VkFormatProperties properties{};
                vkGetPhysicalDeviceFormatProperties(m_ctx->device().physical(),
                    VK_FORMAT_R16G16B16A16_SFLOAT, &properties);
                constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
                if ((properties.optimalTilingFeatures & required) != required) {
                    throw std::runtime_error("PostProcessPass: composed FXAA requires a linearly sampled RGBA16F attachment");
                }
                m_composition = buildPostPipeline(VK_FORMAT_R16G16B16A16_SFLOAT, recipe.stage);
                break;
            }
            case PostStage::Resolve:
                m_resolve = buildPostPipeline(m_colorFormat, recipe.stage);
                break;
            }
        }

        const std::size_t resourceCount =
            static_cast<std::size_t>(m_framesInFlight) * PresentationResourceKey::kMaxViews;
        m_preparedViews.assign(resourceCount, PreparedView{});
        if (m_quality.composedImageFXAA) {
            m_composedSlots.resize(resourceCount);
        }
        m_settingsSlots.resize(resourceCount);
        for (std::size_t i = 0; i < resourceCount; ++i) {
            m_settingsSlots[i].buffer = std::make_unique<vk::Buffer>(
                *m_ctx, sizeof(pbr::PostProcessSettingsUBO),
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
        }
        vk::Image::CreateInfo stubInfo{};
        stubInfo.width = 1;
        stubInfo.height = 1;
        stubInfo.depth = 2;
        stubInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        stubInfo.addressU = stubInfo.addressV = stubInfo.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        m_froxelStub3D = std::make_unique<vk::Image>(*m_ctx, stubInfo);
        constexpr std::uint8_t neutralFroxel[8] = {0, 0, 0, 255, 0, 0, 0, 255};
        m_froxelStub3D->uploadStaged(neutralFroxel, sizeof(neutralFroxel));
    } catch (...) {
        cleanup();
        throw;
    }
}

void PostProcessPass::prepareColorFormat(VkFormat colorFormat) {
    if (colorFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument(
            "PostProcessPass::prepareColorFormat requires a concrete color format");
    }
    if (setLayout() == VK_NULL_HANDLE) {
        throw std::logic_error(
            "PostProcessPass::prepareColorFormat requires an initialized descriptor layout");
    }
    discardPreparedColorFormat();
    try {
        PipelineSlot candidate{};
        for (const auto& recipe : postProcessShaderRecipes(m_quality, kAndroidBuild)) {
            if (recipe.stage == PostStage::Direct) {
                candidate = buildPostPipeline(colorFormat, recipe.stage);
            } else if (recipe.stage == PostStage::Resolve) {
                m_pendingResolve = buildPostPipeline(colorFormat, recipe.stage);
            }
        }
        m_pendingPost = std::move(candidate);
        m_pendingColorFormat = colorFormat;
    } catch (...) {
        discardPreparedColorFormat();
        throw;
    }
}

void PostProcessPass::commitPreparedColorFormat() noexcept {
    if (m_pendingColorFormat == VK_FORMAT_UNDEFINED) return;
    static_assert(std::is_nothrow_move_assignable_v<PipelineSlot>);
    if (m_pendingPost.pipeline) m_post = std::move(m_pendingPost);
    if (m_pendingResolve.pipeline) m_resolve = std::move(m_pendingResolve);
    m_colorFormat = m_pendingColorFormat;
    m_pendingColorFormat = VK_FORMAT_UNDEFINED;
}

void PostProcessPass::discardPreparedColorFormat() noexcept {
    m_pendingPost = {};
    m_pendingResolve = {};
    m_pendingColorFormat = VK_FORMAT_UNDEFINED;
}

CommittedShaderArtifacts PostProcessPass::shaderArtifacts() const {
    CommittedShaderArtifacts result{};
    for (const PipelineSlot* slot : {&m_post, &m_composition, &m_resolve}) {
        if (!slot->pipeline) continue;
        ++result.pipelineCount;
        result.paths.insert(result.paths.end(), slot->shaderPaths.begin(), slot->shaderPaths.end());
    }
    std::sort(result.paths.begin(), result.paths.end());
    result.paths.erase(std::unique(result.paths.begin(), result.paths.end()), result.paths.end());
    return result;
}

void PostProcessPass::releaseDescriptorSets() noexcept {
    for (const auto set : m_postSets) {
        if (set != VK_NULL_HANDLE) m_descAlloc->free(set);
    }
    m_postSets.clear();
}

void PostProcessPass::cleanup() {
    discardPreparedColorFormat();
    m_post = {};
    m_composition = {};
    m_resolve = {};
    m_preparedViews.clear();
    m_boundHandles.clear();
    // The shared pool outlives this owner. Return its capacity on rollback or
    // after GPU retirement, before destroying the referenced buffers/images.
    releaseDescriptorSets();
    for (const auto& slot : m_composedSlots) {
        if (slot.resolveSet != VK_NULL_HANDLE) m_descAlloc->free(slot.resolveSet);
    }
    m_composedSlots.clear();
    m_froxelViews.clear();
    m_froxelSamplers.clear();
    m_froxelStub3D.reset();
    m_settingsSlots.clear();
    if (m_pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_ctx->device().logical(), m_pipelineLayout, nullptr);
        m_pipelineLayout = VK_NULL_HANDLE;
    }
    m_descriptorLayout.reset();
}

void PostProcessPass::initDescriptors(const std::vector<vk::Buffer*>& viewBuffers,
                                      const std::vector<vk::Buffer*>& atmosphereBuffers) {
    const std::size_t resourceCount =
        static_cast<std::size_t>(m_framesInFlight) * PresentationResourceKey::kMaxViews;
    if (!m_post.pipeline || m_settingsSlots.size() != resourceCount || !m_froxelStub3D) {
        throw std::logic_error("PostProcessPass::initDescriptors requires prepare()");
    }
    if (!m_postSets.empty()) {
        throw std::logic_error("PostProcessPass descriptors are already initialized");
    }
    if (viewBuffers.size() != resourceCount ||
        atmosphereBuffers.size() < m_framesInFlight) {
        throw std::invalid_argument(
            "PostProcessPass requires frame × view buffers and frame-scoped atmosphere buffers");
    }
    for (const auto* buffer : viewBuffers) {
        if (!buffer || buffer->handle() == VK_NULL_HANDLE)
            throw std::invalid_argument("PostProcessPass requires valid view buffers");
    }
    for (std::size_t i = 0; i < m_framesInFlight; ++i) {
        if (!atmosphereBuffers[i] || atmosphereBuffers[i]->handle() == VK_NULL_HANDLE)
            throw std::invalid_argument("PostProcessPass requires valid atmosphere buffers");
    }
    try {
        m_postSets.resize(resourceCount);
        m_boundHandles.assign(resourceCount, BoundDescriptorHandles{});
        m_froxelViews.assign(resourceCount, VK_NULL_HANDLE);
        m_froxelSamplers.assign(resourceCount, VK_NULL_HANDLE);
        const VkDescriptorImageInfo froxelStubInfo = m_froxelStub3D
            ? m_froxelStub3D->descriptorInfo() : VkDescriptorImageInfo{};
        for (std::uint32_t frameIndex = 0; frameIndex < m_framesInFlight; ++frameIndex) {
            for (std::uint32_t viewSlot = 0; viewSlot < PresentationResourceKey::kMaxViews; ++viewSlot) {
                const std::size_t i = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
                m_postSets[i] = m_descAlloc->allocate(setLayout());
                VkDescriptorBufferInfo bIView{};
                bIView.buffer = viewBuffers[i]->handle();
                bIView.range  = sizeof(pbr::ViewBlock);
                VkWriteDescriptorSet w{};
                w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet          = m_postSets[i];
                w.dstBinding      = pbr::kPostViewBinding;
                w.descriptorCount = 1;
                w.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                w.pBufferInfo     = &bIView;
                VkDescriptorBufferInfo bISettings{};
                bISettings.buffer = m_settingsSlots[i].buffer->handle();
                bISettings.range  = sizeof(pbr::PostProcessSettingsUBO);
                VkWriteDescriptorSet ws{};
                ws.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                ws.dstSet          = m_postSets[i];
                ws.dstBinding      = pbr::kPostSettingsBinding;
                ws.descriptorCount = 1;
                ws.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                ws.pBufferInfo     = &bISettings;
                VkDescriptorBufferInfo bIAtmos{};
                bIAtmos.buffer = atmosphereBuffers[frameIndex]->handle();
                bIAtmos.range  = sizeof(pbr::AtmosphereBlock);
                VkWriteDescriptorSet wa{};
                wa.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                wa.dstSet          = m_postSets[i];
                wa.dstBinding      = pbr::kPostAtmosphereBinding;
                wa.descriptorCount = 1;
                wa.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                wa.pBufferInfo     = &bIAtmos;
                if (m_froxelStub3D) {
                    VkWriteDescriptorSet wf{};
                    wf.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    wf.dstSet          = m_postSets[i];
                    wf.dstBinding      = pbr::kPostFroxelFogBinding;
                    wf.descriptorCount = 1;
                    wf.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    wf.pImageInfo      = &froxelStubInfo;
                    VkWriteDescriptorSet writes[] = {w, ws, wa, wf};
                    vkUpdateDescriptorSets(m_ctx->device().logical(), 4, writes, 0, nullptr);
                    m_froxelViews[i]    = froxelStubInfo.imageView;
                    m_froxelSamplers[i] = froxelStubInfo.sampler;
                } else {
                    VkWriteDescriptorSet writes[] = {w, ws, wa};
                    vkUpdateDescriptorSets(m_ctx->device().logical(), 3, writes, 0, nullptr);
                }
            }
        }
    } catch (...) {
        // Failed allocations never consume permanent capacity in the shared
        // pool, and the same prepared owner may retry descriptor initialization.
        releaseDescriptorSets();
        throw;
    }
}

void PostProcessPass::updateExposureDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot, vk::Buffer* exposureBuffer) {
    const std::size_t idx = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    const VkBuffer expHandle = exposureBuffer ? exposureBuffer->handle() : VK_NULL_HANDLE;
    if (idx < m_boundHandles.size() &&
        m_boundHandles[idx].exposureBuffer == expHandle &&
        expHandle != VK_NULL_HANDLE) {
        return;
    }
    VkDescriptorBufferInfo bIExp{};
    bIExp.buffer = expHandle;
    bIExp.range  = sizeof(float);
    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = descriptorSet(frameIndex, viewSlot);
    w.dstBinding      = pbr::kPostExposureBinding;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo     = &bIExp;
    vkUpdateDescriptorSets(m_ctx->device().logical(), 1U, &w, 0, nullptr);
    if (idx < m_boundHandles.size()) {
        m_boundHandles[idx].exposureBuffer = expHandle;
    }
}

void PostProcessPass::updateHdrDescriptor(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        VkImageView hdrView, VkSampler hdrSampler) noexcept {
    if (!m_post.pipeline || frameIndex >= m_framesInFlight ||
        viewSlot >= PresentationResourceKey::kMaxViews ||
        hdrView == VK_NULL_HANDLE || hdrSampler == VK_NULL_HANDLE) return;
    const std::size_t idx =
        PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    if (idx >= m_postSets.size() || idx >= m_boundHandles.size() ||
        m_postSets[idx] == VK_NULL_HANDLE) return;
    if (m_boundHandles[idx].hdrView == hdrView &&
        m_boundHandles[idx].hdrSampler == hdrSampler) {
        return;
    }
    auto dev = m_ctx->device().logical();
    VkDescriptorImageInfo iiHdr{};
    iiHdr.sampler     = hdrSampler;
    iiHdr.imageView   = hdrView;
    iiHdr.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    std::array<VkWriteDescriptorSet, 2> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        auto& w = writes[i];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = m_postSets[idx];
        w.dstBinding = i == 1U ? pbr::kPostComposedBinding : pbr::kPostHdrBinding;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &iiHdr;
    }
    vkUpdateDescriptorSets(dev, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
    m_boundHandles[idx].hdrView = hdrView;
    m_boundHandles[idx].hdrSampler = hdrSampler;
}

bool PostProcessPass::hasHdrDescriptor(PresentationResourceKey key, VkImageView hdrView,
                                       VkSampler hdrSampler) const noexcept {
    if (!m_post.pipeline || key.frameSlot >= m_framesInFlight ||
        key.viewSlot >= PresentationResourceKey::kMaxViews ||
        hdrView == VK_NULL_HANDLE || hdrSampler == VK_NULL_HANDLE) return false;
    const std::size_t idx = key.index(m_framesInFlight);
    return idx < m_postSets.size() && idx < m_boundHandles.size() &&
        m_postSets[idx] != VK_NULL_HANDLE && m_boundHandles[idx].hdrView == hdrView &&
        m_boundHandles[idx].hdrSampler == hdrSampler;
}

bool PostProcessPass::hasNormalsDescriptor(PresentationResourceKey key, VkImageView normalsView,
                                           VkSampler normalsSampler) const noexcept {
    if (!m_post.pipeline || key.frameSlot >= m_framesInFlight ||
        key.viewSlot >= PresentationResourceKey::kMaxViews ||
        normalsView == VK_NULL_HANDLE || normalsSampler == VK_NULL_HANDLE) return false;
    const std::size_t idx = key.index(m_framesInFlight);
    return idx < m_postSets.size() && idx < m_boundHandles.size() &&
        m_postSets[idx] != VK_NULL_HANDLE && m_boundHandles[idx].normalsView == normalsView &&
        m_boundHandles[idx].normalsSampler == normalsSampler;
}

void PostProcessPass::updateDepthAndNormalsDescriptor(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        VkImageView depthView, VkSampler depthSampler,
        VkImageView normalsView, VkSampler normalsSampler) noexcept {
    if (frameIndex >= m_framesInFlight || viewSlot >= PresentationResourceKey::kMaxViews) return;
    const std::size_t idx = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    if (idx >= m_postSets.size() || idx >= m_boundHandles.size() ||
        m_postSets[idx] == VK_NULL_HANDLE) return;
    const VkDescriptorSet postSet = m_postSets[idx];
    if (m_boundHandles[idx].depthView == depthView &&
        m_boundHandles[idx].depthSampler == depthSampler &&
        m_boundHandles[idx].normalsView == normalsView &&
        m_boundHandles[idx].normalsSampler == normalsSampler &&
        depthView != VK_NULL_HANDLE &&
        depthSampler != VK_NULL_HANDLE &&
        normalsView != VK_NULL_HANDLE &&
        normalsSampler != VK_NULL_HANDLE) {
        return;
    }
    auto dev = m_ctx->device().logical();
    VkDescriptorImageInfo iiDepth{};
    iiDepth.sampler     = depthSampler;
    iiDepth.imageView   = depthView;
    iiDepth.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo iiNormals{};
    iiNormals.sampler     = normalsSampler;
    iiNormals.imageView   = normalsView;
    iiNormals.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet w[2]{};
    w[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[0].dstSet          = postSet;
    w[0].dstBinding      = pbr::kPostDepthBinding;
    w[0].descriptorCount = 1;
    w[0].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[0].pImageInfo      = &iiDepth;

    w[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[1].dstSet          = postSet;
    w[1].dstBinding      = pbr::kPostNormalBinding;
    w[1].descriptorCount = 1;
    w[1].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[1].pImageInfo      = &iiNormals;

    vkUpdateDescriptorSets(dev, 2U, w, 0, nullptr);
    m_boundHandles[idx].depthView = depthView;
    m_boundHandles[idx].depthSampler = depthSampler;
    m_boundHandles[idx].normalsView = normalsView;
    m_boundHandles[idx].normalsSampler = normalsSampler;
}

void PostProcessPass::updateDepthDescriptor(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        VkImageView depthView, VkSampler depthSampler) noexcept {
    if (frameIndex >= m_framesInFlight || viewSlot >= PresentationResourceKey::kMaxViews ||
        depthView == VK_NULL_HANDLE || depthSampler == VK_NULL_HANDLE) return;
    const std::size_t idx = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    if (idx >= m_postSets.size() || idx >= m_boundHandles.size() ||
        m_postSets[idx] == VK_NULL_HANDLE) return;
    if (m_boundHandles[idx].depthView == depthView &&
        m_boundHandles[idx].depthSampler == depthSampler) return;

    VkDescriptorImageInfo info{};
    info.sampler = depthSampler;
    info.imageView = depthView;
    info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = m_postSets[idx];
    write.dstBinding = pbr::kPostDepthBinding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(m_ctx->device().logical(), 1U, &write, 0, nullptr);
    m_boundHandles[idx].depthView = depthView;
    m_boundHandles[idx].depthSampler = depthSampler;
}

void PostProcessPass::updateFroxelFogDescriptor(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        VkImageView fogView, VkSampler fogSampler) {
    if (!m_froxelStub3D) return;
    const std::size_t resourceIndex =
        PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    const VkImageView resolvedView =
        (fogView != VK_NULL_HANDLE && fogSampler != VK_NULL_HANDLE)
            ? fogView : m_froxelStub3D->view();
    const VkSampler resolvedSampler =
        (fogView != VK_NULL_HANDLE && fogSampler != VK_NULL_HANDLE)
            ? fogSampler : m_froxelStub3D->sampler();
    if (resourceIndex < m_froxelViews.size() &&
        m_froxelViews[resourceIndex] == resolvedView &&
        m_froxelSamplers[resourceIndex] == resolvedSampler) {
        return;
    }
    VkDescriptorImageInfo iiFog{};
    iiFog.sampler     = resolvedSampler;
    iiFog.imageView   = resolvedView;
    iiFog.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = descriptorSet(frameIndex, viewSlot);
    w.dstBinding      = pbr::kPostFroxelFogBinding;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo      = &iiFog;

    vkUpdateDescriptorSets(m_ctx->device().logical(), 1U, &w, 0, nullptr);
    if (resourceIndex < m_froxelViews.size()) {
        m_froxelViews[resourceIndex]    = resolvedView;
        m_froxelSamplers[resourceIndex] = resolvedSampler;
    }
}

void PostProcessPass::validateViewInputs(PresentationResourceKey key,
                                         const FrameViewContext& view) const {
    if (!postProcessWeatherAdmitted(m_usesLeanShader, view.postTime)) {
        throw std::invalid_argument(
            "PostProcessPass: lean Android post requires known, non-animated weather");
    }
    const auto resourceIndex = key.index(m_framesInFlight);
    const auto firstView = PresentationResourceKey{key.frameSlot, 0}.index(m_framesInFlight);
    if (key.viewSlot != view.resourceViewSlot ||
        view.eyeIndex >= PresentationResourceKey::kMaxViews || view.targetImageView == VK_NULL_HANDLE ||
        view.extent.width == 0 || view.extent.height == 0) {
        throw std::invalid_argument("PostProcessPass: invalid composition target contract");
    }
    if (!m_post.pipeline || firstView > m_preparedViews.size() ||
        m_preparedViews.size() - firstView < PresentationResourceKey::kMaxViews ||
        resourceIndex >= m_preparedViews.size() ||
        resourceIndex >= m_postSets.size() || m_postSets[resourceIndex] == VK_NULL_HANDLE ||
        resourceIndex >= m_settingsSlots.size() || !m_settingsSlots[resourceIndex].buffer) {
        throw std::logic_error("PostProcessPass: composition generation is incomplete");
    }
    const auto& buffer = *m_settingsSlots[resourceIndex].buffer;
    if (buffer.handle() == VK_NULL_HANDLE || buffer.location() != vk::BufferLocation::HostVisible ||
        buffer.mapped() == nullptr || buffer.size() < sizeof(pbr::PostProcessSettingsUBO)) {
        throw std::logic_error("PostProcessPass: composition settings buffer is unavailable");
    }
}

void PostProcessPass::beginFrame(std::uint32_t frameSlot) {
    const auto first = PresentationResourceKey{frameSlot, 0}.index(m_framesInFlight);
    for (std::uint32_t view = 0; view < PresentationResourceKey::kMaxViews; ++view) {
        m_preparedViews.at(first + view).prepared = false;
    }
}

void PostProcessPass::prepareView(PresentationResourceKey key, const FrameViewContext& view,
                                 const pbr::PostProcessPushConstantBlock& push,
                                 const pbr::PostProcessSettingsUBO& settings) {
    const auto resourceIndex = key.index(m_framesInFlight);
    auto& current = m_preparedViews.at(resourceIndex);
    if (current.prepared) {
        throw std::logic_error("PostProcessPass: composition view is already prepared");
    }
    validateViewInputs(key, view);
    PreparedView next{};
    next.push = push;
    next.push.viewportOrigin = {static_cast<float>(view.offset.x),
                                static_cast<float>(view.offset.y)};
    next.targetImageView = view.targetImageView;
    next.extent = view.extent;
    next.offset = view.offset;
    next.targetGeneration = view.targetGeneration;
    next.eyeIndex = view.eyeIndex;
    next.useXR = view.useXR;
    next.composedAA = m_quality.composedImageFXAA && settings.fxaaStrength > 0.0f;
    auto& settingsSlot = m_settingsSlots[resourceIndex];
    if (!settingsSlot.valid ||
        std::memcmp(&settingsSlot.cached, &settings, sizeof(settings)) != 0) {
        settingsSlot.buffer->write(&settings, sizeof(settings));
        settingsSlot.cached = settings;
        settingsSlot.valid = true;
    }
    if (next.composedAA) {
        prepareComposedTarget(key, view.extent);
    }
    next.prepared = true;
    current = next;
}

void PostProcessPass::prepareComposedTarget(PresentationResourceKey key, VkExtent2D extent) {
    const auto resourceIndex = key.index(m_framesInFlight);
    // beginFrame is called only after this slot's native fence retires.
    // Unequal output extents and SBS offsets never alias the other eye.
    auto& slot = m_composedSlots.at(resourceIndex);
    std::unique_ptr<vk::Image> candidate;
    if (!slot.target || slot.target->width() != extent.width || slot.target->height() != extent.height) {
        vk::Image::CreateInfo info{};
        info.width = extent.width;
        info.height = extent.height;
        info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        info.addressU = info.addressV = info.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxLod = 0.0f;
        candidate = std::make_unique<vk::Image>(*m_ctx, info);
    }
    const bool newSet = slot.resolveSet == VK_NULL_HANDLE;
    // Allocate before publishing either owner. Failure preserves the old
    // image/descriptor pair; no graph for this view has been declared yet.
    const VkDescriptorSet set = newSet ? m_descAlloc->allocate(setLayout()) : slot.resolveSet;
    if (newSet || candidate) {
        const auto imageInfo = (candidate ? candidate.get() : slot.target.get())->descriptorInfo();
        const VkDescriptorBufferInfo settingsInfo{
            m_settingsSlots[resourceIndex].buffer->handle(), 0, sizeof(pbr::PostProcessSettingsUBO)};
        std::array<VkWriteDescriptorSet, 2> writes{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = set;
        writes[0].dstBinding = pbr::kPostComposedBinding;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &imageInfo;
        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = set;
        writes[1].dstBinding = pbr::kPostSettingsBinding;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[1].pBufferInfo = &settingsInfo;
        // The dedicated resolve module uses only bindings 6 and 8. The scene
        // composition set always keeps binding8 on its HDR fallback.
        vkUpdateDescriptorSets(m_ctx->device().logical(),
            static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
        if (candidate) slot.target = std::move(candidate);
        slot.resolveSet = set;
    }
}

void PostProcessPass::recordExposureInputs(PresentationResourceKey key, bool autoExposureEnabled,
        float minLogLum, float maxLogLum, bool exposureValueKnown) {
    auto& view = m_preparedViews.at(key.index(m_framesInFlight));
    if (!view.prepared) throw std::logic_error("PostProcessPass: composition view was not prepared");
    view.autoExposureEnabled = autoExposureEnabled;
    view.autoExposureMinLogLum = minLogLum;
    view.autoExposureMaxLogLum = maxLogLum;
    view.exposureValueKnown = exposureValueKnown;
}

const PostProcessPass::PreparedView& PostProcessPass::preparedView(PresentationResourceKey key) const {
    const auto& prepared = m_preparedViews.at(key.index(m_framesInFlight));
    if (!prepared.prepared) {
        throw std::logic_error("PostProcessPass: composition view was not prepared");
    }
    return prepared;
}

RenderPostDisplayObservation PostProcessPass::recordedDisplayCore(
        PresentationResourceKey key, std::uint64_t targetGeneration) const {
    const auto& view = preparedView(key);
    if (!targetGeneration || view.targetGeneration != targetGeneration || !view.exposureValueKnown) return {};
#if defined(__ANDROID__)
    if (m_usesLeanShader) return {};
#endif
    const auto& push = view.push;
    const auto& settings = m_settingsSlots.at(key.index(m_framesInFlight)).cached;
    RenderPostDisplayObservation result{};
    result.targetGeneration = targetGeneration;
    result.manualExposure = push.exposure; result.toneMapCurveId = push.curveId;
    result.bloomStrength = push.bloomStrength; result.vignetteStrength = push.vignetteStrength;
    result.vignetteInner = push.vignetteInner; result.vignetteOuter = push.vignetteOuter;
    result.fxaaStrength = settings.fxaaStrength; result.fxaaEdgeThreshold = settings.fxaaEdgeThreshold;
    result.fxaaEdgeThresholdMin = settings.fxaaEdgeThresholdMin; result.fxaaSubpix = settings.fxaaSubpix;
    result.autoExposureEnabled = view.autoExposureEnabled;
    result.autoExposureMinLogLum = view.autoExposureMinLogLum;
    result.autoExposureMaxLogLum = view.autoExposureMaxLogLum;
    return result;
}

RenderOutputEncodingObservation PostProcessPass::recordedOutputEncoding(
        PresentationResourceKey key, std::uint64_t targetGeneration) const {
    const auto& view = preparedView(key);
    if (!targetGeneration || view.targetGeneration != targetGeneration || !m_post.pipeline) return {};
    RenderOutputEncodingObservation result{};
    result.targetGeneration = targetGeneration;
    result.nativeColorFormat = static_cast<std::int32_t>(m_colorFormat);
    result.shaderSrgbEncode = m_post.specialization.softwareSrgbEncode;
    result.attachmentSrgbEncode = vk::isSrgbFormat(m_colorFormat);
    result.attachmentSrgbEncodeKnown = result.attachmentSrgbEncode ||
        vk::requiresSoftwareSrgbEncode(m_colorFormat);
    result.composedImageAa = view.composedAA;
    result.finalPostShaders = view.composedAA ? m_resolve.pipeline->shaderContentIdentity()
                                            : m_post.pipeline->shaderContentIdentity();
    result.finalSpecialization = view.composedAA ? m_resolve.specialization : m_post.specialization;
    if (view.composedAA) {
        result.compositionShaders = m_composition.pipeline->shaderContentIdentity();
        result.compositionSpecialization = m_composition.specialization;
    }
    return result;
}

vk::GpuImageFormation PostProcessPass::recordedImageFormation(
        PresentationResourceKey key, bool autoExposureEnabled) const {
#if defined(__ANDROID__)
    if (m_usesLeanShader) {
        const auto& push = preparedView(key).push;
        const auto curve = push.curveId >= 0 && push.curveId < pbr::kTonemapCurveCount
            ? push.curveId : static_cast<std::int32_t>(pbr::TonemapCurve::ACES);
        return {.known = true, .exposureScale = push.exposure,
                .tonemapCurve = static_cast<std::uint32_t>(curve),
                .domain = vk::GpuImageDomain::QuestLeanComposite,
                .ditherCodeAmplitude = 0.0f,
                .autoExposureEnabled = autoExposureEnabled};
    }
#else
    (void)key;
    (void)autoExposureEnabled;
#endif
    return {};
}

void PostProcessPass::validatePreparedView(PresentationResourceKey key,
                                          const FrameViewContext& view) const {
    const auto& prepared = preparedView(key);
    if (key.viewSlot != view.resourceViewSlot ||
        prepared.targetImageView != view.targetImageView ||
        prepared.extent.width != view.extent.width || prepared.extent.height != view.extent.height ||
        prepared.eyeIndex != view.eyeIndex || prepared.useXR != view.useXR ||
        prepared.targetGeneration != view.targetGeneration ||
        prepared.offset.x != view.offset.x || prepared.offset.y != view.offset.y) {
        throw std::logic_error("PostProcessPass: declared target differs from prepared composition");
    }
}

void PostProcessPass::execute(const vk::FrameContext& fc) {
    const PresentationResourceKey key{fc.frameIndex, 0};
    if (preparedView(key).composedAA) {
        throw std::logic_error("PostProcessPass: composed AA requires graph-declared composition and resolve");
    }
    FrameViewContext view{};
    view.targetImageView = fc.swapchainImageView;
    view.extent = fc.extent;
    view.targetGeneration = preparedView(key).targetGeneration;
    validatePreparedView(key, view);
    executeView(fc.cmd, key);
}

void PostProcessPass::executeView(VkCommandBuffer cmd, PresentationResourceKey key,
                                  const TextPass* textOverlay) const {
    const auto& prepared = preparedView(key);
    const auto resourceIndex = key.index(m_framesInFlight);
    const auto& pipeline = prepared.composedAA ? *m_resolve.pipeline : *m_post.pipeline;
    const auto set = prepared.composedAA ? m_composedSlots.at(resourceIndex).resolveSet : m_postSets.at(resourceIndex);
    recordView(cmd, key, pipeline, set, prepared.targetImageView, prepared.offset, textOverlay);
}

const vk::Image* PostProcessPass::composedTarget(PresentationResourceKey key) const {
    return preparedView(key).composedAA ? m_composedSlots.at(key.index(m_framesInFlight)).target.get() : nullptr;
}

void PostProcessPass::executeCompositionView(VkCommandBuffer cmd, PresentationResourceKey key) const {
    const auto* target = composedTarget(key);
    if (!target || !m_composition.pipeline) {
        throw std::logic_error("PostProcessPass: composed AA view is not prepared");
    }
    recordView(cmd, key, *m_composition.pipeline, m_postSets.at(key.index(m_framesInFlight)),
               target->view(), {0, 0}, nullptr);
}

void PostProcessPass::recordView(VkCommandBuffer cmd, PresentationResourceKey key,
        const vk::Pipeline& pipeline, VkDescriptorSet set, VkImageView targetImageView,
        VkOffset2D targetOffset, const TextPass* textOverlay) const {
    const auto& prepared = preparedView(key);
    const auto targetExtent = prepared.extent;
    auto push = prepared.push;
    push.viewportOrigin = {static_cast<float>(targetOffset.x), static_cast<float>(targetOffset.y)};
    VkRenderingAttachmentInfo swapAtt{};
    swapAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    swapAtt.imageView   = targetImageView;
    swapAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    swapAtt.loadOp      = (targetOffset.x != 0 || targetOffset.y != 0)
        ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    swapAtt.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri2{};
    ri2.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri2.renderArea.offset    = targetOffset;
    ri2.renderArea.extent    = targetExtent;
    ri2.layerCount           = 1;
    ri2.colorAttachmentCount = 1;
    ri2.pColorAttachments    = &swapAtt;

    vkCmdBeginRendering(cmd, &ri2);

    VkViewport vp{};
    vp.x = static_cast<float>(targetOffset.x);
    vp.y = static_cast<float>(targetOffset.y);
    vp.width = static_cast<float>(targetExtent.width);
    vp.height = static_cast<float>(targetExtent.height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp);

    VkRect2D scissor{};
    scissor.offset = targetOffset;
    scissor.extent = targetExtent;
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeline.layout(),
                            0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, pipeline.layout(),
                       VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);

    if (textOverlay != nullptr && textOverlay->hasGlyphs(key.frameSlot)) {
        textOverlay->recordCommands(cmd, key.frameSlot, targetExtent, targetOffset,
                                    true, prepared.eyeIndex, !prepared.useXR);
    }

    vkCmdEndRendering(cmd);
}

} // namespace mgfx
