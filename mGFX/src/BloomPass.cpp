// BloomPass.cpp — selected-color bloom mip chain.
//
// One mip-chain image per frame-in-flight × presentation view. The chain is rendered between
// the scene HDR pass and the tonemap post pass:
//   Pass 0 (extract):     selected color → bloom mip 0 (blend OFF)
//   Pass 1.. (downsample) bloom mip i-1 → mip i       (blend OFF)
//   Pass 2.. (upsample)   bloom mip i+1 → mip i       (additive blend)
//
// At chain end every mip is left in SHADER_READ_ONLY so the next downstream
// pass (post.frag's binding 1) sees the declared output. The graph establishes
// the chain's color-attachment entry and retains its producer writes across
// the sampled-readable exit. Quality-off product paths bind a black fallback
// without allocating or scheduling this owner.

#include "BloomPass.h"
#include "mgfx/pbr/BloomUniformPacker.h"
#include "mgfx/vk/Common.h"

#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>

namespace mgfx {

namespace {
void recordImageTransitionMip(VkCommandBuffer cmd, VkImage img,
                              std::uint32_t mipLevel,
                              VkImageLayout oldL, VkImageLayout newL,
                              VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                              VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 b{};
    b.sType            = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask     = srcStage;
    b.srcAccessMask    = srcAccess;
    b.dstStageMask     = dstStage;
    b.dstAccessMask    = dstAccess;
    b.oldLayout        = oldL;
    b.newLayout        = newL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image            = img;
    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mipLevel, 1, 0, 1 };
    VkDependencyInfo di{};
    di.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers    = &b;
    vkCmdPipelineBarrier2(cmd, &di);
}

SceneTargetShape uniformBloomShape(VkExtent2D extent, std::uint32_t viewCount) {
    SceneTargetShape shape{};
    shape.viewCount = viewCount;
    for (auto& viewExtent : shape.viewExtents) viewExtent = extent;
    return shape;
}

void requireUniformBloomShape(const SceneTargetShape& shape) {
    if (!shape.valid()) throw std::invalid_argument("BloomPass requires a valid view shape");
    const auto first = shape.extent(0);
    for (std::uint32_t view = 1; view < shape.viewCount; ++view) {
        const auto extent = shape.extent(view);
        if (extent.width != first.width || extent.height != first.height)
            throw std::invalid_argument("BloomPass requires equal view extents");
    }
}
}

BloomPass::BloomPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, const BloomPassConfig& cfg)
    : m_ctx(ctx), m_descAlloc(descAlloc), m_cfg(cfg), m_bloomFormat(cfg.hdrFormat) {
    if (m_ctx && m_ctx->device().physical() != VK_NULL_HANDLE) {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(
            m_ctx->device().physical(), VK_FORMAT_B10G11R11_UFLOAT_PACK32, &fp);
        constexpr VkFormatFeatureFlags kRequiredBloomFeatures =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((fp.optimalTilingFeatures & kRequiredBloomFeatures) == kRequiredBloomFeatures) {
            m_bloomFormat = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        }
    }
}

BloomPass::~BloomPass() {
    destroy();
}

VkFormat BloomPass::resolveBloomFormat() const noexcept {
    if (m_ctx && m_ctx->device().physical() != VK_NULL_HANDLE) {
        constexpr VkFormat kCompactBloomFormat = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        constexpr VkFormatFeatureFlags kRequiredFeatures =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(
            m_ctx->device().physical(), kCompactBloomFormat, &props);
        if ((props.optimalTilingFeatures & kRequiredFeatures) == kRequiredFeatures) {
            return kCompactBloomFormat;
        }
    }
    return m_cfg.hdrFormat;
}

void BloomPass::bindSourceDescriptor(std::size_t resourceIndex, VkImageView sourceView) {
    if (!m_targetShape.valid() ||
        resourceIndex % PresentationResourceKey::kMaxViews >= m_targetShape.viewCount) {
        throw std::logic_error("BloomPass: source binding is outside the active view family");
    }
    if (resourceIndex >= m_sourceSets.size() || resourceIndex >= m_sourceViews.size()) {
        return;
    }
    if (m_sourceViews[resourceIndex] == sourceView && m_sourceSets[resourceIndex] != VK_NULL_HANDLE) {
        return;
    }
    if (m_sourceSets[resourceIndex] == VK_NULL_HANDLE) {
        m_sourceSets[resourceIndex] = m_descAlloc->allocate(m_setLayout);
    }
    auto dev = m_ctx->device().logical();
    VkDescriptorImageInfo imageInfo{};
    imageInfo.sampler     = m_sampler;
    imageInfo.imageView   = sourceView;
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet write{};
    write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet          = m_sourceSets[resourceIndex];
    write.dstBinding      = pbr::kBloomSrcBinding;
    write.descriptorCount = 1;
    write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo      = &imageInfo;
    vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    m_sourceViews[resourceIndex] = sourceView;
}

void BloomPass::initialize(VkExtent2D hdrExtent, const std::vector<VkImageView>& sourceViews, const std::vector<VkDescriptorSet>& postSets) {
    initialize(uniformBloomShape(hdrExtent, PresentationResourceKey::kMaxViews), sourceViews, postSets);
}

void BloomPass::initialize(const SceneTargetShape& targetShape,
                           const std::vector<VkImageView>& sourceViews,
                           const std::vector<VkDescriptorSet>& postSets) {
    // A disabled standalone owner does not create any bloom resources.
    if (!m_cfg.enabled) return;
    requireUniformBloomShape(targetShape);
    const VkExtent2D hdrExtent = targetShape.extent(0);
    m_bloomFormat = resolveBloomFormat();
    auto dev = m_ctx->device().logical();

    // Linear / clamp-to-edge sampler. Bloom's own passes sample one mip per
    // draw through distinct VkImageViews, while post/SSR can sample the full
    // chain with textureLod for rough reflection blur.
    {
        VkSamplerCreateInfo sci{};
        sci.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter    = VK_FILTER_LINEAR;
        sci.minFilter    = VK_FILTER_LINEAR;
        sci.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod       = static_cast<float>(pbr::kMaxBloomMips - 1u);
        sci.borderColor  = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        VK_CHECK(vkCreateSampler(dev, &sci, nullptr, &m_sampler));
    }

    m_setLayout = vk::DescriptorSetLayoutBuilder()
        .addBinding(pbr::kBloomSrcBinding,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    VK_SHADER_STAGE_FRAGMENT_BIT)
        .build(dev);

    // Stable slot/view capacity belongs to this admitted Bloom owner. Product
    // Basic/Mobile paths own no BloomPass and bind a separate black fallback.
    m_targets.resize(resourceCount());

    ensureRuntimeResources(sourceViews, hdrExtent);

    // Initial allocation at the live HDR extent. Subsequent resizes are
    // chained from recreateHdrTargetsIfNeeded.
    recreateTargetsIfNeeded(targetShape, postSets);
}

void BloomPass::ensureRuntimeResources(const std::vector<VkImageView>& sourceViews,
                                      VkExtent2D sourceExtent) {
    if (!m_ctx || !m_descAlloc) {
        throw std::runtime_error(
            "BloomPass::ensureRuntimeResources: engine descriptor context is not initialized");
    }
    if (m_sampler == VK_NULL_HANDLE || m_setLayout == VK_NULL_HANDLE) {
        throw std::runtime_error(
            "BloomPass::ensureRuntimeResources: bloom sampler/layout not initialized");
    }
    if (sourceViews.size() != resourceCount() || sourceViews.empty() ||
        sourceExtent.width == 0 || sourceExtent.height == 0) {
        throw std::runtime_error(
            "BloomPass::ensureRuntimeResources: color sources are not ready");
    }
    for (const auto& view : sourceViews) {
        if (view == VK_NULL_HANDLE) {
            throw std::runtime_error(
                "BloomPass::ensureRuntimeResources: a color source view is not ready");
        }
    }
    if (m_targets.empty()) {
        m_targets.resize(resourceCount());
    }

    // Two pipelines that differ only in blend state. They both share
    // shaders/post.vert (the standard full-screen triangle), the bloom.frag
    // passId dispatcher, and a single owned VkPipelineLayout (m_pipelineLayout).
    // Keep preparation idempotent across extent candidates without recreating
    // stable pipelines or layouts.
    if (m_pipelineLayout == VK_NULL_HANDLE &&
        m_ctx->device().logical() != VK_NULL_HANDLE) {
        const std::array<VkDescriptorSetLayout, 1> setLayouts = { m_setLayout };
        m_pipelineLayout = vk::createPipelineLayout(
            m_ctx->device().logical(),
            setLayouts,
            sizeof(pbr::BloomPushConstantBlock),
            VK_SHADER_STAGE_FRAGMENT_BIT);
    }

    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath   = "shaders/post.vert.spv";
#if defined(__ANDROID__)
    // Quest: 5-tap downsample / 4-tap upsample kernels, identical layout.
    pci.fragmentShaderPath = "shaders/mobile/bloom_quest.frag.spv";
#else
    pci.fragmentShaderPath = "shaders/bloom.frag.spv";
#endif
    // The two pipeline slots share these exact paths. Build the cold snapshot
    // before native preparation and publish it only after the full stable
    // pipeline and source-descriptor preparation succeeds.
    const bool commitArtifacts = !hasCommittedShaderArtifacts();
    CommittedShaderArtifacts artifacts;
    if (commitArtifacts) {
        artifacts.pipelineCount = 2;
        artifacts.paths = {pci.vertexShaderPath, pci.fragmentShaderPath};
        std::sort(artifacts.paths.begin(), artifacts.paths.end());
        artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()), artifacts.paths.end());
    }
    pci.colorFormat        = m_bloomFormat;
    pci.depthFormat        = VK_FORMAT_UNDEFINED;
    pci.depthTest          = false;
    pci.cullMode           = VK_CULL_MODE_NONE;
    pci.frontFace          = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    pci.vertexInput        = vk::noVertexInput();
    pci.pushConstantSize   = sizeof(pbr::BloomPushConstantBlock);
    pci.pushConstantStages = VK_SHADER_STAGE_FRAGMENT_BIT;
    pci.setLayouts         = { m_setLayout };
    pci.sharedLayout       = m_pipelineLayout;
    pci.alphaBlend         = false;
    pci.additiveBlend      = false;
    if (!m_combinePipeline) {
        m_combinePipeline = std::make_unique<vk::Pipeline>(*m_ctx, pci);
    }

    pci.alphaBlend         = false;
    pci.additiveBlend      = true;
    if (!m_additivePipeline) {
        m_additivePipeline = std::make_unique<vk::Pipeline>(*m_ctx, pci);
    }

    // Input publication uses the coordinator's selected source, not a second
    // implicit HDR choice. Allocate all stable storage before descriptor writes.
    if (m_sourceSets.size() != resourceCount()) {
        m_sourceSets.assign(resourceCount(), VK_NULL_HANDLE);
    }
    if (m_sourceViews.size() != resourceCount()) {
        m_sourceViews.assign(resourceCount(), VK_NULL_HANDLE);
    }
    for (std::size_t i = 0; i < resourceCount(); ++i) {
        if (m_sourceSets[i] == VK_NULL_HANDLE) {
            m_sourceSets[i] = m_descAlloc->allocate(m_setLayout);
        }
    }
    publishSourceDescriptors(sourceViews, sourceExtent);
    if (commitArtifacts) m_shaderArtifacts = std::move(artifacts);
}

CommittedShaderArtifacts BloomPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

void BloomPass::publishSourceDescriptors(const std::vector<VkImageView>& sourceViews,
                                        VkExtent2D sourceExtent, bool force) noexcept {
    const std::size_t count = resourceCount();
    for (std::size_t i = 0; i < count; ++i) {
        // Layout and sampler are fixed for this descriptor generation. Reuse
        // only within an accepted target generation; publication forces a rewrite
        // rather than treating recycled native handle values as object identity.
        if (!force && m_sourceViews[i] == sourceViews[i]) continue;
        const VkDescriptorImageInfo imageInfo{
            .sampler     = m_sampler,
            .imageView   = sourceViews[i],
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkWriteDescriptorSet w{};
        w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet          = m_sourceSets[i];
        w.dstBinding      = pbr::kBloomSrcBinding;
        w.descriptorCount = 1;
        w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo      = &imageInfo;
        vkUpdateDescriptorSets(m_ctx->device().logical(), 1, &w, 0, nullptr);
        m_sourceViews[i] = sourceViews[i];
    }
    m_sourceExtent = sourceExtent;
}

void BloomPass::refreshRuntimeState(const std::vector<VkImageView>& sourceViews, VkExtent2D sourceExtent) {
    if (!m_cfg.enabled) {
        return;
    }
    ensureRuntimeResources(sourceViews, sourceExtent);
    // caller must call recreateTargetsIfNeeded with postSets.
}

void BloomPass::destroyTargetImages(BloomTarget& target) noexcept {
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    for (auto& mip : target.mips) {
        if (mip.view) {
            vkDestroyImageView(dev, mip.view, nullptr);
            mip.view = VK_NULL_HANDLE;
        }
        mip.width = 0;
        mip.height = 0;
        // sampleSet is stable descriptor capacity and is intentionally kept.
    }
    if (target.fullView) {
        vkDestroyImageView(dev, target.fullView, nullptr);
        target.fullView = VK_NULL_HANDLE;
    }
    if (target.image) {
        vkDestroyImage(dev, target.image, nullptr);
        target.image = VK_NULL_HANDLE;
    }
    if (target.memory) {
        m_ctx->freeMemory(target.memory);
        target.memory = VK_NULL_HANDLE;
    }
    target.mipCount = 0;
}

void BloomPass::destroyGeneration(TargetGeneration& generation) noexcept {
    for (auto& target : generation.targets) destroyTargetImages(target);
}

void BloomPass::discardPreparedTargets() noexcept {
    if (!m_preparedTargets) return;
    destroyGeneration(*m_preparedTargets);
    m_preparedTargets.reset();
}

void BloomPass::destroy() {
    m_shaderArtifacts = {};
    if (!m_ctx) return;
    discardPreparedTargets();

    for (auto& target : m_targets) {
        destroyTargetImages(target);
        for (auto& mip : target.mips) mip.sampleSet = VK_NULL_HANDLE;
    }
    m_targets.clear();
    m_sourceSets.clear();
    m_sourceViews.clear();
    m_sourceExtent = {0, 0};
    m_targetShape = {};
    m_baseExtent = {0, 0};
    m_mipCountAlloc = 0;

    auto dev = m_ctx->device().logical();
    m_combinePipeline.reset();
    m_additivePipeline.reset();
    if (m_pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(dev, m_pipelineLayout, nullptr);
        m_pipelineLayout = VK_NULL_HANDLE;
    }
    if (m_sampler) {
        vkDestroySampler(dev, m_sampler, nullptr);
        m_sampler = VK_NULL_HANDLE;
    }
    if (m_setLayout) {
        vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
        m_setLayout = VK_NULL_HANDLE;
    }
}

void BloomPass::stubPostDescriptor(const std::vector<VkDescriptorSet>& postSets, VkDescriptorImageInfo stubInfo) {
    if (!postSets.empty()) {
        const std::size_t count = resourceCount();
        std::vector<VkWriteDescriptorSet> writes;
        writes.reserve(count);
        for (std::size_t f = 0; f < count; ++f) {
            VkWriteDescriptorSet w{};
            w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet          = postSets[f];
            w.dstBinding      = pbr::kPostBloomBinding;
            w.descriptorCount = 1;
            w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo      = &stubInfo;
            writes.push_back(w);
            if (f < m_targets.size()) {
                m_targets[f].boundPostSet = postSets[f];
                m_targets[f].boundPostFullView = stubInfo.imageView;
                m_targets[f].boundPostSampler = stubInfo.sampler;
            }
        }
        if (!writes.empty()) {
            vkUpdateDescriptorSets(
                m_ctx->device().logical(),
                static_cast<std::uint32_t>(writes.size()),
                writes.data(),
                0,
                nullptr);
        }
    }
}

void BloomPass::ensureTargetDescriptorCapacity(std::uint32_t mipCountReq) {
    if (m_targets.empty()) {
        m_targets.resize(resourceCount());
    }
    if (m_targets.size() != resourceCount()) {
        throw std::runtime_error(
            "BloomPass target refresh cannot change frames-in-flight without rebuilding descriptor capacity");
    }
    for (auto& target : m_targets) {
        for (std::uint32_t mipIndex = 0; mipIndex < mipCountReq; ++mipIndex) {
            auto& mip = target.mips[mipIndex];
            if (mip.sampleSet == VK_NULL_HANDLE) {
                mip.sampleSet = m_descAlloc->allocate(m_setLayout);
                mip.boundSampleView = VK_NULL_HANDLE;
                mip.boundSampleSampler = VK_NULL_HANDLE;
            }
        }
    }
}

bool BloomPass::prepareTargetsIfNeeded(VkExtent2D hdrExtent) {
    if (hdrExtent.width == 0 || hdrExtent.height == 0) {
        discardPreparedTargets();
        return false;
    }
    const auto views = m_targetShape.valid() ? m_targetShape.viewCount :
        PresentationResourceKey::kMaxViews;
    return prepareTargetsIfNeeded(uniformBloomShape(hdrExtent, views));
}

bool BloomPass::prepareTargetsIfNeeded(const SceneTargetShape& targetShape) {
    discardPreparedTargets();
    if (!m_cfg.enabled) return false;
    requireUniformBloomShape(targetShape);
    const VkExtent2D hdrExtent = targetShape.extent(0);

    const auto mipPlan = pbr::computeBloomMipChainPlan(
        hdrExtent.width, hdrExtent.height, m_cfg.mipCount);
    const VkExtent2D baseExtent{
        mipPlan.baseExtent.width,
        mipPlan.baseExtent.height};
    const std::uint32_t mipCountReq = mipPlan.mipCount;

    bool liveReady =
        m_targets.size() == resourceCount() &&
        m_baseExtent.width == baseExtent.width &&
        m_baseExtent.height == baseExtent.height &&
        m_mipCountAlloc == mipCountReq &&
        m_targetShape == targetShape &&
        !m_targets.empty();
    if (liveReady) {
        for (std::size_t i = 0; i < m_targets.size(); ++i) {
            const auto& target = m_targets[i];
            const bool active = i % PresentationResourceKey::kMaxViews < targetShape.viewCount;
            const auto expectedMips = active ? mipCountReq : 1u;
            const auto expectedWidth = active ? baseExtent.width : 1u;
            const auto expectedHeight = active ? baseExtent.height : 1u;
            if (target.image == VK_NULL_HANDLE || target.memory == VK_NULL_HANDLE ||
                target.fullView == VK_NULL_HANDLE ||
                target.mipCount != expectedMips || target.mips[0].width != expectedWidth ||
                target.mips[0].height != expectedHeight) {
                liveReady = false;
                break;
            }
            for (std::uint32_t mipIndex = 0; mipIndex < expectedMips; ++mipIndex) {
                const auto& mip = target.mips[mipIndex];
                if (mip.view == VK_NULL_HANDLE || mip.sampleSet == VK_NULL_HANDLE ||
                    mip.width != (active ? mipPlan.mips[mipIndex].width : 1u) ||
                    mip.height != (active ? mipPlan.mips[mipIndex].height : 1u)) {
                    liveReady = false;
                    break;
                }
            }
            if (!liveReady) break;
        }
    }
    if (liveReady) return false;

    // Descriptor sets are stable capacity, not extent-owned target state. Any
    // fallible allocation happens before creating the private image generation.
    ensureTargetDescriptorCapacity(mipCountReq);

    auto pending = std::make_unique<TargetGeneration>();
    pending->targets.resize(resourceCount());
    pending->targetShape = targetShape;
    pending->baseExtent = baseExtent;
    pending->mipCountAlloc = mipCountReq;

    // Reuse stable descriptor-set handles without rewriting them until commit.
    for (std::size_t i = 0; i < resourceCount(); ++i) {
        pending->targets[i].boundPostSet = m_targets[i].boundPostSet;
        // A new generation always rewrites bindings, even if Vulkan recycles
        // the same numeric handle for a different image view.
        for (std::uint32_t mipIndex = 0; mipIndex < pbr::kMaxBloomMips; ++mipIndex) {
            pending->targets[i].mips[mipIndex].sampleSet =
                m_targets[i].mips[mipIndex].sampleSet;
        }
    }

    auto& dev = m_ctx->device();
    try {
        for (std::size_t i = 0; i < pending->targets.size(); ++i) {
            auto& target = pending->targets[i];
            const bool active = i % PresentationResourceKey::kMaxViews < targetShape.viewCount;
            const VkExtent2D targetExtent = active ? baseExtent : VkExtent2D{1, 1};
            target.mipCount = active ? mipCountReq : 1u;

            VkImageCreateInfo ici{};
            ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = m_bloomFormat;
            ici.extent = {targetExtent.width, targetExtent.height, 1};
            ici.mipLevels = target.mipCount;
            ici.arrayLayers = 1;
            ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling = VK_IMAGE_TILING_OPTIMAL;
            ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VK_CHECK(vkCreateImage(dev.logical(), &ici, nullptr, &target.image));

            VkMemoryRequirements mr{};
            vkGetImageMemoryRequirements(dev.logical(), target.image, &mr);
            VkMemoryAllocateInfo mai{};
            mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mai.allocationSize = mr.size;
            mai.memoryTypeIndex = vk::findMemoryType(
                dev.memoryProps(), mr.memoryTypeBits,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VK_CHECK(m_ctx->allocateMemory(&mai, nullptr, &target.memory));
            VK_CHECK(vkBindImageMemory(dev.logical(), target.image, target.memory, 0));

            for (std::uint32_t mipIndex = 0; mipIndex < target.mipCount; ++mipIndex) {
                auto& mip = target.mips[mipIndex];
                mip.width = active ? mipPlan.mips[mipIndex].width : 1u;
                mip.height = active ? mipPlan.mips[mipIndex].height : 1u;

                VkImageViewCreateInfo ivi{};
                ivi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                ivi.image = target.image;
                ivi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                ivi.format = m_bloomFormat;
                ivi.subresourceRange = {
                    VK_IMAGE_ASPECT_COLOR_BIT, mipIndex, 1, 0, 1};
                VK_CHECK(vkCreateImageView(dev.logical(), &ivi, nullptr, &mip.view));
            }

            VkImageViewCreateInfo fvi{};
            fvi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            fvi.image = target.image;
            fvi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            fvi.format = m_bloomFormat;
            fvi.subresourceRange = {
                VK_IMAGE_ASPECT_COLOR_BIT, 0, target.mipCount, 0, 1};
            VK_CHECK(vkCreateImageView(dev.logical(), &fvi, nullptr, &target.fullView));
        }
    } catch (...) {
        destroyGeneration(*pending);
        throw;
    }

    m_preparedTargets = std::move(pending);
    return true;
}

void BloomPass::commitPreparedTargets() noexcept {
    if (!m_preparedTargets) return;

    TargetGeneration& pending = *m_preparedTargets;
    std::swap(m_targetShape, pending.targetShape);
    const VkExtent2D oldBaseExtent = m_baseExtent;
    const std::uint32_t oldMipCount = m_mipCountAlloc;
    m_baseExtent = pending.baseExtent;
    m_mipCountAlloc = pending.mipCountAlloc;
    pending.baseExtent = oldBaseExtent;
    pending.mipCountAlloc = oldMipCount;
    m_targets.swap(pending.targets);

    destroyGeneration(pending);
    m_preparedTargets.reset();
}

void BloomPass::validateTargetPublication(
        const std::vector<VkDescriptorSet>& postSets) const {
    if (!m_cfg.enabled) return;
    const std::vector<BloomTarget>& targets =
        m_preparedTargets ? m_preparedTargets->targets : m_targets;
    const SceneTargetShape& shape = m_preparedTargets
        ? m_preparedTargets->targetShape : m_targetShape;
    const VkExtent2D baseExtent = m_preparedTargets
        ? m_preparedTargets->baseExtent : m_baseExtent;
    const std::uint32_t activeMips = m_preparedTargets
        ? m_preparedTargets->mipCountAlloc : m_mipCountAlloc;

    if (!shape.valid() || targets.size() != resourceCount() ||
        (!postSets.empty() && postSets.size() != resourceCount())) {
        throw std::runtime_error(
            "BloomPass target publication cardinality does not match frame/view resources");
    }
    const auto plan = pbr::computeBloomMipChainPlan(
        shape.extent(0).width, shape.extent(0).height, m_cfg.mipCount);
    if (activeMips != plan.mipCount || baseExtent.width != plan.baseExtent.width ||
        baseExtent.height != plan.baseExtent.height)
        throw std::runtime_error("BloomPass target publication does not match the shape mip plan");
    for (std::size_t i = 0; i < resourceCount(); ++i) {
        const bool active = i % PresentationResourceKey::kMaxViews < shape.viewCount;
        const std::uint32_t mipCount = active ? activeMips : 1u;
        const VkExtent2D extent = active ? baseExtent : VkExtent2D{1, 1};
        if ((!postSets.empty() && postSets[i] == VK_NULL_HANDLE) ||
            targets[i].image == VK_NULL_HANDLE || targets[i].memory == VK_NULL_HANDLE ||
            targets[i].fullView == VK_NULL_HANDLE ||
            targets[i].mipCount != mipCount || mipCount == 0 ||
            mipCount > pbr::kMaxBloomMips || targets[i].mips[0].width != extent.width ||
            targets[i].mips[0].height != extent.height) {
            throw std::runtime_error(
                "BloomPass target publication contains an incomplete target generation");
        }
        for (std::uint32_t mipIndex = 0; mipIndex < mipCount; ++mipIndex) {
            const auto& mip = targets[i].mips[mipIndex];
            if (mip.view == VK_NULL_HANDLE || mip.sampleSet == VK_NULL_HANDLE ||
                mip.width != (active ? plan.mips[mipIndex].width : 1u) ||
                mip.height != (active ? plan.mips[mipIndex].height : 1u)) {
                throw std::runtime_error(
                    "BloomPass target publication contains an incomplete mip generation");
            }
        }
    }
}

void BloomPass::publishTargetDescriptors(
        const std::vector<VkDescriptorSet>& postSets) noexcept {
    if (!m_cfg.enabled) return;
    const std::size_t count = resourceCount();

    for (std::size_t i = 0; i < count; ++i) {
        // A single target has at most kMaxBloomMips source descriptors and
        // one post descriptor. Commit cannot allocate host storage after the
        // old target generation has been swapped out.
        std::array<VkDescriptorImageInfo, pbr::kMaxBloomMips + 1u> imageInfos{};
        std::array<VkWriteDescriptorSet, pbr::kMaxBloomMips + 1u> writes{};
        std::uint32_t writeCount = 0;
        auto& target = m_targets[i];
        for (std::uint32_t mipIndex = 0; mipIndex < pbr::kMaxBloomMips; ++mipIndex) {
            auto& mip = target.mips[mipIndex];
            if (mip.sampleSet == VK_NULL_HANDLE) continue;
            const VkImageView sampleView = mipIndex < target.mipCount
                ? mip.view : target.mips[0].view;
            if (mip.boundSampleView != sampleView ||
                mip.boundSampleSampler != m_sampler ||
                sampleView == VK_NULL_HANDLE ||
                m_sampler == VK_NULL_HANDLE) {
                auto& imageInfo = imageInfos[writeCount];
                imageInfo = VkDescriptorImageInfo{
                    .sampler = m_sampler,
                    .imageView = sampleView,
                    .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                };
                auto& write = writes[writeCount++];
                write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.dstSet = mip.sampleSet;
                write.dstBinding = pbr::kBloomSrcBinding;
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo = &imageInfo;
                mip.boundSampleView = sampleView;
                mip.boundSampleSampler = m_sampler;
            }
        }

        const VkDescriptorSet postSet = postSets.empty() ? target.boundPostSet : postSets[i];
        if (postSet != VK_NULL_HANDLE && (target.boundPostSet != postSet ||
            target.boundPostFullView != target.fullView ||
            target.boundPostSampler != m_sampler ||
            target.fullView == VK_NULL_HANDLE ||
            m_sampler == VK_NULL_HANDLE)) {
            auto& imageInfo = imageInfos[writeCount];
            imageInfo = VkDescriptorImageInfo{
                .sampler = m_sampler,
                .imageView = target.fullView,
                .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            };
            auto& write = writes[writeCount++];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = postSet;
            write.dstBinding = pbr::kPostBloomBinding;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &imageInfo;
            target.boundPostSet = postSet;
            target.boundPostFullView = target.fullView;
            target.boundPostSampler = m_sampler;
        }
        if (writeCount != 0)
            vkUpdateDescriptorSets(m_ctx->device().logical(), writeCount, writes.data(), 0, nullptr);
    }
}

void BloomPass::recreateTargetsIfNeeded(
        VkExtent2D hdrExtent, const std::vector<VkDescriptorSet>& postSets) {
    try {
        const bool changed = prepareTargetsIfNeeded(hdrExtent);
        if (!m_cfg.enabled || hdrExtent.width == 0 || hdrExtent.height == 0) return;
        validateTargetPublication(postSets);
        if (changed) commitPreparedTargets();
        publishTargetDescriptors(postSets);
    } catch (...) {
        discardPreparedTargets();
        throw;
    }
}

BloomPass::Output BloomPass::prepareView(std::uint32_t frameIndex, std::uint32_t viewSlot,
                                       VkImageView sourceView, VkExtent2D sourceExtent) const {
    if (!m_targetShape.valid() || viewSlot >= m_targetShape.viewCount)
        throw std::logic_error("BloomPass: view is outside the active view family");
    const std::size_t targetIndex = resourceIndex(frameIndex, viewSlot);
    if (!m_cfg.enabled || !m_combinePipeline || !m_additivePipeline ||
        m_sampler == VK_NULL_HANDLE || targetIndex >= m_targets.size() ||
        targetIndex >= m_sourceSets.size() || targetIndex >= m_sourceViews.size() ||
        m_sourceSets[targetIndex] == VK_NULL_HANDLE || sourceView == VK_NULL_HANDLE ||
        m_sourceViews[targetIndex] != sourceView ||
        sourceExtent.width == 0 || sourceExtent.height == 0 ||
        sourceExtent.width != m_targetShape.extent(viewSlot).width ||
        sourceExtent.height != m_targetShape.extent(viewSlot).height ||
        sourceExtent.width != m_sourceExtent.width ||
        sourceExtent.height != m_sourceExtent.height) {
        throw std::logic_error("BloomPass: view input does not match a complete published binding");
    }
    const auto& target = m_targets[targetIndex];
    if (target.image == VK_NULL_HANDLE || target.memory == VK_NULL_HANDLE ||
        target.fullView == VK_NULL_HANDLE ||
        target.mipCount == 0 || target.mipCount > pbr::kMaxBloomMips ||
        m_baseExtent.width == 0 || m_baseExtent.height == 0 ||
        (target.boundPostSet != VK_NULL_HANDLE &&
         (target.boundPostFullView != target.fullView || target.boundPostSampler != m_sampler))) {
        throw std::logic_error("BloomPass: admitted view has no complete output chain");
    }
    for (std::uint32_t mipIndex = 0; mipIndex < target.mipCount; ++mipIndex) {
        const auto& mip = target.mips[mipIndex];
        if (mip.view == VK_NULL_HANDLE || mip.sampleSet == VK_NULL_HANDLE ||
            mip.width == 0 || mip.height == 0 || mip.boundSampleView != mip.view ||
            mip.boundSampleSampler != m_sampler) {
            throw std::logic_error("BloomPass: admitted view has an incomplete output mip");
        }
    }
    return {target.image, target.fullView, {target.mips[0].width, target.mips[0].height}, target.mipCount};
}

void BloomPass::render(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot) {
    if (!m_targetShape.valid() || viewSlot >= m_targetShape.viewCount)
        throw std::logic_error("BloomPass: view is outside the active view family");
    // prepareView validated this synchronous borrow before graph sealing. An
    // admitted producer must record its writes rather than silently skip them.
    const std::size_t targetIndex = resourceIndex(frameIndex, viewSlot);
    if (targetIndex >= m_sourceViews.size())
        throw std::logic_error("BloomPass: view source is not available");
    (void)prepareView(frameIndex, viewSlot, m_sourceViews[targetIndex], m_sourceExtent);
    const auto& bt = m_targets.at(targetIndex);
    const vk::Pipeline* boundPipeline = nullptr;
    VkDescriptorSet boundSrcSet = VK_NULL_HANDLE;

    // Helper lambda that records (transition → render → transition) for
    // a single mip-level draw. Keeps the chain loop terse and the layout
    // state machine inline.
    auto runPass = [&](std::uint32_t dstMipLevel,
                       const BloomMip& dst,
                       VkDescriptorSet srcSet,
                       const pbr::BloomPushConstantBlock& push,
                       vk::Pipeline& pipeline,
                       VkAttachmentLoadOp loadOp,
                       VkImageLayout entryLayout) {
        // The graph already transitioned every mip for its first overwrite.
        // Only additive revisits need a local sampled -> attachment dependency.
        if (entryLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            recordImageTransitionMip(cmd, bt.image, dstMipLevel,
                entryLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
                    | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
        }

        VkRenderingAttachmentInfo att{};
        att.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        att.imageView   = dst.view;
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp      = loadOp;
        att.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        att.clearValue.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };

        VkExtent2D ext{ dst.width, dst.height };
        VkRenderingInfo ri{};
        ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea.extent    = ext;
        ri.layerCount           = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments    = &att;
        vkCmdBeginRendering(cmd, &ri);

        // Graphics pipeline bindings persist across dynamic rendering scopes
        // within the same primary command buffer. Bind only when switching
        // between m_combinePipeline (extract + downsample) and m_additivePipeline
        // (upsample), while always updating viewport/scissor for the mip extent.
        if (boundPipeline != &pipeline) {
            pipeline.bindAndSetViewport(cmd, ext);
            boundPipeline = &pipeline;
        } else {
            vk::Pipeline::setViewportAndScissor(cmd, ext);
        }
        if (boundSrcSet != srcSet) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                     pipeline.layout(),
                                     /*firstSet*/0, 1, &srcSet, 0, nullptr);
            boundSrcSet = srcSet;
        }
        vkCmdPushConstants(cmd, pipeline.layout(),
                            VK_SHADER_STAGE_FRAGMENT_BIT,
                            0, sizeof(push), &push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);

        // Transition back so the next pass can sample this mip.
        recordImageTransitionMip(cmd, bt.image, dstMipLevel,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    };

    // ─── Pass 0: bright-pass extract — HDR → bloom mip 0 ──────────────────
    {
        const auto& mip0 = bt.mips[0];
        // Filter offsets use source texels, not the half-resolution output's
        // texels. The selected source extent is published with its descriptor.
        const pbr::BloomPushConstantBlock push = pbr::packBloomExtractPushConstants(
            m_sourceExtent.width, m_sourceExtent.height, m_cfg.threshold);
        runPass(/*dstMipLevel*/0, mip0, m_sourceSets[targetIndex], push,
                 *m_combinePipeline, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }

    // ─── Pass 1..N-1: downsample — mip i-1 → mip i ────────────────────────
    for (std::uint32_t i = 1; i < bt.mipCount; ++i) {
        const auto& src = bt.mips[i - 1];
        const auto& dst = bt.mips[i];
        const pbr::BloomPushConstantBlock push =
            pbr::packBloomDownsamplePushConstants(src.width, src.height);
        runPass(/*dstMipLevel*/i, dst, src.sampleSet, push,
                 *m_combinePipeline, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }

    // ─── Pass N-1..0: upsample (additive blend) — mip i+1 → mip i ─────────
    // We walk *down* from the top (smallest) mip to mip 0. For each step
    // the destination already holds its downsampled value (left
    // SHADER_READ_ONLY by the loop above) so we use LOAD_OP_LOAD and
    // additive blend to accumulate the larger-mip contribution on top.
    for (std::uint32_t i = bt.mipCount - 1; i > 0; --i) {
        const std::uint32_t dstLevel = i - 1;
        const auto& src = bt.mips[i];
        const auto& dst = bt.mips[dstLevel];
        const pbr::BloomPushConstantBlock push =
            pbr::packBloomUpsamplePushConstants(src.width, src.height, m_cfg.intensity);
        runPass(dstLevel, dst, src.sampleSet, push,
                 *m_additivePipeline, VK_ATTACHMENT_LOAD_OP_LOAD,
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
}

void BloomPass::setMipCount(std::uint32_t n) {
    m_cfg.mipCount = std::clamp(n, 1u, pbr::kMaxBloomMips);
    // Defer the actual reallocation to the next runFrame's resize-aware
    // recreate pass; spending a vkDeviceWaitIdle here would stall the
    // frame queue if a caller flips it mid-loop.
}

void BloomPass::initialize(const SceneTargetShape& targetShape, VkImageView defaultHdrView) {
    const std::size_t total = resourceCount();
    std::vector<VkImageView> hdrViews(total, defaultHdrView);
    std::vector<VkDescriptorSet> dummySets;
    initialize(targetShape, hdrViews, dummySets);
}

void BloomPass::resize(const SceneTargetShape& targetShape, VkImageView defaultHdrView) {
    if (!m_cfg.enabled) return;
    requireUniformBloomShape(targetShape);
    if (defaultHdrView == VK_NULL_HANDLE || !m_ctx || m_sampler == VK_NULL_HANDLE ||
        m_sourceSets.size() != resourceCount() || m_sourceViews.size() != resourceCount() ||
        std::any_of(m_sourceSets.begin(), m_sourceSets.end(),
                    [](VkDescriptorSet set) { return set == VK_NULL_HANDLE; }))
        throw std::invalid_argument("BloomPass: resize source descriptors are not ready");
    const std::size_t total = resourceCount();
    std::vector<VkImageView> hdrViews(total, defaultHdrView);
    std::vector<VkDescriptorSet> dummySets;
    recreateTargetsIfNeeded(targetShape, dummySets);
    // The caller may have replaced the source generation with recycled native
    // handle values, so do not infer object identity from equal handles here.
    publishSourceDescriptors(hdrViews, targetShape.extent(0), true);
}

void BloomPass::ensureRuntimeResources(const std::vector<VkImageView>& hdrViews) {
    const VkExtent2D ext = m_targetShape.valid() ? m_targetShape.extent(0) : VkExtent2D{1, 1};
    ensureRuntimeResources(hdrViews, ext);
}

void BloomPass::recreateTargetsIfNeeded(const SceneTargetShape& targetShape,
                                        const std::vector<VkDescriptorSet>& postSets) {
    try {
        const bool changed = prepareTargetsIfNeeded(targetShape);
        if (!m_cfg.enabled) return;
        validateTargetPublication(postSets);
        if (changed) commitPreparedTargets();
        publishTargetDescriptors(postSets);
    } catch (...) {
        discardPreparedTargets();
        throw;
    }
}

void BloomPass::render(VkCommandBuffer cmd, std::uint32_t frameIndex,
                       std::uint32_t viewSlot, VkImageView sourceView) {
    if (!m_targetShape.valid() || viewSlot >= m_targetShape.viewCount)
        throw std::logic_error("BloomPass: view is outside the active view family");
    (void)resourceIndex(frameIndex, viewSlot);
    if (sourceView != VK_NULL_HANDLE) {
        bindSourceDescriptor(resourceIndex(frameIndex, viewSlot), sourceView);
    }
    render(cmd, frameIndex, viewSlot);
}

void BloomPass::refreshRuntimeState(const std::vector<VkImageView>& hdrViews,
                                    const SceneTargetShape& targetShape) {
    if (!m_cfg.enabled) return;
    requireUniformBloomShape(targetShape);
    if (targetShape != m_targetShape)
        throw std::logic_error("BloomPass: source shape differs from the accepted generation");
    const VkExtent2D ext = targetShape.extent(0);
    refreshRuntimeState(hdrViews, ext);
}

void BloomPass::refreshRuntimeState() {
    refreshRuntimeState(m_sourceViews, m_sourceExtent);
}

void BloomPass::prepare() {
    // IRenderPass hook
}

void BloomPass::cleanup() {
    destroy();
}

void BloomPass::execute(const vk::FrameContext& fc) {
    (void)fc;
}

void BloomPass::validate(std::vector<std::string>& /*failures*/) const {}

}  // namespace mgfx
