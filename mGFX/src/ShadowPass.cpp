// ShadowPass.cpp — shadow targets, multi-light atlas, shadow pipeline,
// PSSM cascade math, atlas-tile assignment.

#include "ShadowPass.h"
#include "mgfx/ShadowCasterBounds.h"
#include "vk/RenderGraph.h"
#include "MeshPass.h"
#include "mgfx/DrawQueue.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/math/Projection.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/pbr/ShadowUniformPacker.h"
#include "mgfx/vk/ShaderVariant.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

namespace mgfx {
namespace {

enum class ShadowPipelineVariant : std::uint8_t {
    OpaqueSingleSided,
    OpaqueDoubleSided,
    MaskedSingleSided,
    MaskedDoubleSided,
};

vk::Pipeline::CreateInfo makeShadowPipelineCreateInfo(
        VkDescriptorSetLayout viewSetLayout,
        VkDescriptorSetLayout materialSetLayout,
        ShadowPipelineVariant variant,
        bool compact = false,
        VkPipelineLayout sharedLayout = VK_NULL_HANDLE,
        bool rigid32 = false,
        bool affine64 = false) {
    const bool masked =
        variant == ShadowPipelineVariant::MaskedSingleSided ||
        variant == ShadowPipelineVariant::MaskedDoubleSided;
    const bool doubleSided =
        variant == ShadowPipelineVariant::OpaqueDoubleSided ||
        variant == ShadowPipelineVariant::MaskedDoubleSided;

    vk::Pipeline::CreateInfo pci{};
    if (compact) {
        pci.vertexShaderPath = masked ? "shaders/shadow_compact.vert.spv"
                                      : "shaders/shadow_compact_opaque.vert.spv";
    } else if (affine64 || rigid32) {
        std::vector<std::pair<std::string, std::string>> defines;
        if (rigid32) defines.emplace_back("MGFX_MESH_RIGID32", "1");
        if (affine64) defines.emplace_back("MGFX_MESH_AFFINE64", "1");
        pci.vertexShaderPath = vk::shaderVariantPath(
            masked ? "shaders/shadow.vert" : "shaders/shadow_opaque.vert",
            defines);
    } else {
        pci.vertexShaderPath = masked ? "shaders/shadow.vert.spv"
                                      : "shaders/shadow_opaque.vert.spv";
    }
    // Opaque depth-only shadow pipelines omit VK_SHADER_STAGE_FRAGMENT_BIT so
    // TBDR GPUs (Adreno 740) run hardware double-rate Z-only rasterization.
    pci.fragmentShaderPath = masked ? "shaders/shadow.frag.spv" : "";
    pci.colorFormat        = VK_FORMAT_UNDEFINED;
    pci.depthFormat        = VK_FORMAT_D32_SFLOAT;
    pci.depthTest          = true;
    pci.cullMode           = doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_FRONT_BIT;
    pci.frontFace          = vk::kProjectedFrontFace;
    pci.vertexInput = compact
        ? vk::compactVertexInputDescription()
        : affine64
            ? (masked ? vk::affine64ShadowVertexInputDescription(rigid32)
                      : vk::affine64ShadowOpaqueVertexInputDescription(rigid32))
            : rigid32
                ? (masked ? vk::rigid32ShadowVertexInputDescription()
                          : vk::rigid32ShadowOpaqueVertexInputDescription())
                : (masked ? vk::shadowVertexInputDescription()
                          : vk::shadowOpaqueVertexInputDescription());
    pci.pushConstantSize   = sizeof(pbr::MeshPushConstantBlock);
    pci.setLayouts         = { viewSetLayout };
    if (masked) {
        pci.setLayouts.push_back(materialSetLayout);
    }
    pci.sharedLayout       = sharedLayout;
    return pci;
}

void transitionDepthToShaderRead(VkCommandBuffer cmd,
                                 VkImage image,
                                 VkPipelineStageFlags2 dstStageMask) noexcept {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstStageMask = dstStageMask;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};

    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace

ShadowPass::ShadowPass(vk::Context* ctx, const ShadowPassConfig& cfg)
    : m_ctx(ctx), m_cfg(cfg) {
    m_cascadeResourceIds.fill(vk::kInvalidResourceID);
    for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
        m_cascadeNames[c] = "ShadowCascade_" + std::to_string(c);
        m_passCascadeNames[c] = "Pass_ShadowCascade_" + std::to_string(c);
    }
    m_atlasName = "ShadowAtlas";
    m_passAtlasName = "Pass_ShadowAtlas";
    m_passShadowMapsToReadName = "Pass_ShadowMaps_ToShaderRead";
}

ShadowPass::~ShadowPass() {
    destroy();
}

void ShadowPass::initialize(VkDescriptorSetLayout viewSetLayout, VkDescriptorSetLayout materialSetLayout) {
    // Initialization is not a replacement transaction. A failed attempt must
    // never publish a partial list as a completed shadow generation.
    m_shaderArtifactsReady = false;
    m_shaderArtifacts.pipelineCount = 0;
    m_shaderArtifacts.paths.clear();
    invalidateShadowAtlasAdmission();
    const std::uint32_t F = m_cfg.framesInFlight;
    auto& dev = m_ctx->device();
    auto  dlog = dev.logical();

    {
        VkSamplerCreateInfo sci{};
        sci.sType         = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter     = VK_FILTER_LINEAR;
        sci.minFilter     = VK_FILTER_LINEAR;
        sci.mipmapMode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.compareEnable = VK_TRUE;
        sci.compareOp     = VK_COMPARE_OP_LESS_OR_EQUAL;
        sci.borderColor   = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        sci.maxLod        = 1.0f;
        VK_CHECK(vkCreateSampler(dlog, &sci, nullptr, &m_sampler));
    }

    m_cascadeSplits = computeCascadeSplits(m_cfg.shadowZNear, m_cfg.shadowZFar);

    constexpr std::array<std::uint8_t, 4> kWhiteRGBA8{0xFFu, 0xFFu, 0xFFu, 0xFFu};
    m_atlasStub = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_atlasStub->uploadStaged(kWhiteRGBA8.data(), kWhiteRGBA8.size());

    constexpr float kFarDepth = 1.0f;
    m_depthStub = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_D32_SFLOAT,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    });
    m_depthStub->uploadStaged(&kFarDepth, sizeof(kFarDepth));

    m_settledSlots.assign(F, SettledCascadeSlot{});
    for (std::uint32_t f = 0; f < F; ++f) {
        m_settledSlots[f].nextDistantCascade = ((f & 1U) == 0U) ? 1U : 2U;
    }
    m_pendingSlots.assign(F, PendingCascadeSlot{});
    m_activeCascadeMask = kAllCascadesMask;

    // When shadow rendering is disabled for the generation (e.g., Basic tier or
    // explicit shadow-off configuration), skip cascade/atlas target allocation
    // AND skip creating the 2 shadow pipeline layouts + 8 shadow VkPipelines.
    // The 1x1 depth/atlas stubs and compare sampler above are all that
    // ViewOrchestrator requires to keep set = 0 descriptor bindings valid.
    if (!m_cfg.shadowsEnabled) {
        m_shaderArtifactsReady = true;
        return;
    }

    m_targets.resize(F);
    const std::uint32_t activeCascades =
        std::clamp<std::uint32_t>(m_cfg.shadowCascadeCount, 1u, pbr::kNumShadowCascades);
    for (auto& target : m_targets) {
        for (std::uint32_t c = 0; c < activeCascades; ++c) {
            auto& cascade = target.cascades[c];
            VkImageCreateInfo ici{};
            ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ici.imageType     = VK_IMAGE_TYPE_2D;
            ici.format        = VK_FORMAT_D32_SFLOAT;
            ici.extent        = { m_cfg.shadowMapSize, m_cfg.shadowMapSize, 1 };
            ici.mipLevels     = 1;
            ici.arrayLayers   = 1;
            ici.samples       = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
            ici.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                              | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VK_CHECK(vkCreateImage(dlog, &ici, nullptr, &cascade.image));

            VkMemoryRequirements mr{};
            vkGetImageMemoryRequirements(dlog, cascade.image, &mr);
            VkMemoryAllocateInfo mai{};
            mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mai.allocationSize  = mr.size;
            mai.memoryTypeIndex = vk::findMemoryType(dev.memoryProps(),
                                                              mr.memoryTypeBits,
                                                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VK_CHECK(m_ctx->allocateMemory(&mai, nullptr, &cascade.memory));
            VK_CHECK(vkBindImageMemory(dlog, cascade.image, cascade.memory, 0));

            VkImageViewCreateInfo ivi{};
            ivi.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivi.image    = cascade.image;
            ivi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivi.format   = VK_FORMAT_D32_SFLOAT;
            ivi.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
            VK_CHECK(vkCreateImageView(dlog, &ivi, nullptr, &cascade.view));
        }
    }

    m_atlases.assign(F, ShadowAtlas{});

    if (m_cfg.shadowAtlasSize > 0) {
        for (auto& atlas : m_atlases) {
            VkImageCreateInfo ici{};
            ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ici.imageType     = VK_IMAGE_TYPE_2D;
            ici.format        = VK_FORMAT_D32_SFLOAT;
            ici.extent        = { m_cfg.shadowAtlasSize, m_cfg.shadowAtlasSize, 1 };
            ici.mipLevels     = 1;
            ici.arrayLayers   = 1;
            ici.samples       = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
            ici.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                              | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VK_CHECK(vkCreateImage(dlog, &ici, nullptr, &atlas.image));

            VkMemoryRequirements mr{};
            vkGetImageMemoryRequirements(dlog, atlas.image, &mr);
            VkMemoryAllocateInfo mai{};
            mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mai.allocationSize  = mr.size;
            mai.memoryTypeIndex = vk::findMemoryType(dev.memoryProps(),
                                                              mr.memoryTypeBits,
                                                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VK_CHECK(m_ctx->allocateMemory(&mai, nullptr, &atlas.memory));
            VK_CHECK(vkBindImageMemory(dlog, atlas.image, atlas.memory, 0));

            VkImageViewCreateInfo ivi{};
            ivi.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivi.image    = atlas.image;
            ivi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivi.format   = VK_FORMAT_D32_SFLOAT;
            ivi.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
            VK_CHECK(vkCreateImageView(dlog, &ivi, nullptr, &atlas.view));
        }
        m_ownedAtlasSize = m_cfg.shadowAtlasSize;
    }

    if (dlog != VK_NULL_HANDLE) {
        const std::array<VkDescriptorSetLayout, 1> opaqueSetLayouts = {
            viewSetLayout
        };
        m_opaquePipelineLayout = vk::createPipelineLayout(
            dlog,
            opaqueSetLayouts,
            sizeof(pbr::MeshPushConstantBlock),
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);

        const std::array<VkDescriptorSetLayout, 2> maskedSetLayouts = {
            viewSetLayout, materialSetLayout
        };
        m_maskedPipelineLayout = vk::createPipelineLayout(
            dlog,
            maskedSetLayouts,
            sizeof(pbr::MeshPushConstantBlock),
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    }

    CommittedShaderArtifacts artifacts;
    artifacts.paths.reserve(kShadowPipelineCount * 2U);
    for (const FrameDrawIndex::ShadowBucket bucket :
         FrameDrawIndex::shadowBucketOrder()) {
        const auto key = FrameDrawIndex::shadowBucketKey(bucket);
        const ShadowPipelineVariant variant = key.alphaTested
            ? (key.doubleSided ? ShadowPipelineVariant::MaskedDoubleSided
                               : ShadowPipelineVariant::MaskedSingleSided)
            : (key.doubleSided ? ShadowPipelineVariant::OpaqueDoubleSided
                               : ShadowPipelineVariant::OpaqueSingleSided);
        const VkPipelineLayout sharedLayout = key.alphaTested
            ? m_maskedPipelineLayout
            : m_opaquePipelineLayout;
        auto pci = makeShadowPipelineCreateInfo(
            viewSetLayout, materialSetLayout, variant, key.compact, sharedLayout);
        artifacts.paths.push_back(pci.vertexShaderPath);
        artifacts.paths.push_back(pci.fragmentShaderPath);
        m_shadowPipelines[static_cast<std::size_t>(bucket)] =
            std::make_unique<vk::Pipeline>(*m_ctx, pci);
        ++artifacts.pipelineCount;
    }
    if (m_cfg.rigid32ShadowsEnabled) {
        for (std::size_t slot = 0; slot < m_rigid32ShadowPipelines.size(); ++slot) {
            const bool alphaTested = (slot & 2u) != 0u;
            const bool doubleSided = (slot & 1u) != 0u;
            const ShadowPipelineVariant variant = alphaTested
                ? (doubleSided ? ShadowPipelineVariant::MaskedDoubleSided
                               : ShadowPipelineVariant::MaskedSingleSided)
                : (doubleSided ? ShadowPipelineVariant::OpaqueDoubleSided
                               : ShadowPipelineVariant::OpaqueSingleSided);
            const VkPipelineLayout sharedLayout = alphaTested
                ? m_maskedPipelineLayout
                : m_opaquePipelineLayout;
            auto pci = makeShadowPipelineCreateInfo(
                viewSetLayout, materialSetLayout, variant, false, sharedLayout, true);
            artifacts.paths.push_back(pci.vertexShaderPath);
            artifacts.paths.push_back(pci.fragmentShaderPath);
            m_rigid32ShadowPipelines[slot] = std::make_unique<vk::Pipeline>(*m_ctx, pci);
            ++artifacts.pipelineCount;
        }
        for (std::size_t slot = 0; slot < m_affine64ShadowPipelines.size(); ++slot) {
            const bool rigid32 = (slot & 4u) != 0u;
            const bool alphaTested = (slot & 2u) != 0u;
            const bool doubleSided = (slot & 1u) != 0u;
            const ShadowPipelineVariant variant = alphaTested
                ? (doubleSided ? ShadowPipelineVariant::MaskedDoubleSided
                               : ShadowPipelineVariant::MaskedSingleSided)
                : (doubleSided ? ShadowPipelineVariant::OpaqueDoubleSided
                               : ShadowPipelineVariant::OpaqueSingleSided);
            const VkPipelineLayout sharedLayout = alphaTested
                ? m_maskedPipelineLayout
                : m_opaquePipelineLayout;
            auto pci = makeShadowPipelineCreateInfo(
                viewSetLayout, materialSetLayout, variant, false, sharedLayout, rigid32, true);
            artifacts.paths.push_back(pci.vertexShaderPath);
            artifacts.paths.push_back(pci.fragmentShaderPath);
            m_affine64ShadowPipelines[slot] = std::make_unique<vk::Pipeline>(*m_ctx, pci);
            ++artifacts.pipelineCount;
        }
    }
    std::sort(artifacts.paths.begin(), artifacts.paths.end());
    artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()),
                          artifacts.paths.end());
    m_shaderArtifacts = std::move(artifacts);
    m_shaderArtifactsReady = true;
}

void ShadowPass::destroy() {
    m_shaderArtifactsReady = false;
    m_shaderArtifacts.pipelineCount = 0;
    m_shaderArtifacts.paths.clear();
    invalidateShadowAtlasAdmission();
    for (auto& pipeline : m_affine64ShadowPipelines) pipeline.reset();
    for (auto& pipeline : m_rigid32ShadowPipelines) pipeline.reset();
    for (auto& pipeline : m_shadowPipelines) pipeline.reset();
    if (m_ctx && m_ctx->device().logical() != VK_NULL_HANDLE) {
        auto dlog = m_ctx->device().logical();
        if (m_maskedPipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(dlog, m_maskedPipelineLayout, nullptr);
            m_maskedPipelineLayout = VK_NULL_HANDLE;
        }
        if (m_opaquePipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(dlog, m_opaquePipelineLayout, nullptr);
            m_opaquePipelineLayout = VK_NULL_HANDLE;
        }
    }

    for (auto& t : m_targets) {
        for (auto& c : t.cascades) {
            if (c.view)   vkDestroyImageView(m_ctx->device().logical(), c.view, nullptr);
            if (c.image)  vkDestroyImage(m_ctx->device().logical(), c.image, nullptr);
            if (c.memory) m_ctx->freeMemory(c.memory);
        }
    }
    m_targets.clear();

    for (auto& a : m_atlases) {
        if (a.view)   vkDestroyImageView(m_ctx->device().logical(), a.view, nullptr);
        if (a.image)  vkDestroyImage(m_ctx->device().logical(), a.image, nullptr);
        if (a.memory) m_ctx->freeMemory(a.memory);
    }
    m_atlases.clear();
    m_ownedAtlasSize = 0;
    m_shadowAtlasAdmission = {};

    if (m_sampler) {
        vkDestroySampler(m_ctx->device().logical(), m_sampler, nullptr);
        m_sampler = VK_NULL_HANDLE;
    }
    m_atlasStub.reset();
    m_depthStub.reset();
    m_settledSlots.clear();
    m_pendingSlots.clear();
    m_preparedCascadesValid = false;
    m_activeCascadeMask = kAllCascadesMask;
}

void ShadowPass::resetPerFrame(std::uint32_t frameIndex) noexcept {
    m_preparedCascadesValid = false;
    m_activeCascadeMask = kAllCascadesMask;
    if (frameIndex < m_pendingSlots.size()) {
        m_pendingSlots[frameIndex] = PendingCascadeSlot{};
    }
}

void ShadowPass::settleTemporalFrame(std::uint32_t frameIndex, bool accepted) noexcept {
    if (frameIndex >= m_settledSlots.size() || frameIndex >= m_pendingSlots.size()) {
        return;
    }
    auto& pending = m_pendingSlots[frameIndex];
    if (accepted && pending.prepared && pending.renderedMask != 0U) {
        auto& slot = m_settledSlots[frameIndex];
        for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
            if ((pending.renderedMask & (1U << c)) == 0U) continue;
            auto& cs = slot.cascades[c];
            cs.valid = true;
            cs.completeCasterCoverage = pending.completeCasterCoverage;
            cs.targetGeneration = pending.targetGeneration;
            cs.viewCount = pending.viewCount;
            cs.toLight = pending.toLight;
            cs.eyes = pending.eyes;
            cs.forwards = pending.forwards;
            cs.matrix = pending.matrices[c];
        }
        const bool renderedC1 = (pending.renderedMask & (1U << 1U)) != 0U;
        const bool renderedC2 = (pending.renderedMask & (1U << 2U)) != 0U;
        if (renderedC1 && !renderedC2) {
            slot.nextDistantCascade = 2U;
        } else if (renderedC2 && !renderedC1) {
            slot.nextDistantCascade = 1U;
        } else if (renderedC1 && renderedC2) {
            slot.nextDistantCascade = ((frameIndex & 1U) == 0U) ? 1U : 2U;
        }
    }
    pending = PendingCascadeSlot{};
}

void ShadowPass::noteRecordedCascade(std::uint32_t frameIndex, std::uint32_t cascade) noexcept {
    if (frameIndex >= m_pendingSlots.size() || cascade >= pbr::kNumShadowCascades) return;
    auto& pending = m_pendingSlots[frameIndex];
    if (pending.prepared && (pending.activeMask & (1U << cascade)) != 0U)
        pending.renderedMask |= 1U << cascade;
}

void ShadowPass::validate(std::vector<std::string>& failures) const {
    if (m_cfg.shadowsEnabled && !pipelinesAvailable()) {
        failures.push_back("quality.shadowsEnabled but shadow pipelines missing");
    }
}

bool ShadowPass::pipelinesAvailable() const noexcept {
    for (const auto& pipeline : m_shadowPipelines) {
        if (!pipeline) return false;
    }
    return true;
}

bool ShadowPass::rigid32ShadowPipelinesAvailable() const noexcept {
    if (!m_cfg.shadowsEnabled || !m_cfg.rigid32ShadowsEnabled) return false;
    for (const auto& pipeline : m_rigid32ShadowPipelines) {
        if (!pipeline) return false;
    }
    return true;
}

bool ShadowPass::affine64ShadowPipelinesAvailable() const noexcept {
    if (!m_cfg.shadowsEnabled || !m_cfg.rigid32ShadowsEnabled) return false;
    for (const auto& pipeline : m_affine64ShadowPipelines) {
        if (!pipeline) return false;
    }
    return true;
}


math::vec3 ShadowPass::computeCascadeSplits(float near, float far, float lambda) const {
    return pbr::computeSafeCascadeSplits(near, far, lambda, m_cfg.shadowCascadeCount);
}

std::array<math::mat4, pbr::kNumShadowCascades>
ShadowPass::computeCascadeLightSpaceMatrices(const pbr::LightsBlock* lb, const Camera& cam, float aspect) const {
    bool valid = false;
    m_cascadeLightMatrices = pbr::computeCascadeLightSpaceMatricesPack(
        lb, cam, aspect, m_cfg.shadowZFar, m_cfg.shadowMapSize, 0.65f, &valid,
        m_cfg.shadowCascadeCount);
    m_cascadeLightMatricesValid = valid;
    if (m_cascadeLightMatricesValid) {
        const std::uint32_t activeCascades =
            std::clamp<std::uint32_t>(m_cfg.shadowCascadeCount, 1u, pbr::kNumShadowCascades);
        for (std::uint32_t c = 0; c < activeCascades; ++c) {
            pbr::extractFrustumClipPlanes(
                m_cascadeLightMatrices[c], m_cascadeFrustumPlanes[c].data());
        }
    }
    return m_cascadeLightMatrices;
}

std::optional<ShadowPass::CascadeFrame> ShadowPass::prepareCascadeFrame(
        const pbr::LightsBlock* lb,
        const FrameViews& family,
        std::uint32_t frameIndex) const {
    m_preparedCascadesValid = false;
    m_activeCascadeMask = kAllCascadesMask;
    const bool slotTrackable =
        frameIndex < m_settledSlots.size() && frameIndex < m_pendingSlots.size();
    if (slotTrackable) {
        m_pendingSlots[frameIndex] = PendingCascadeSlot{};
    }
    if (!lb || lb->activeCount == 0U || lb->lights[0].positionKind.w != 0.0f ||
        family.count == 0U || family.count > family.views.size() ||
        m_cfg.shadowMapSize <= 2U || !std::isfinite(m_cfg.shadowZFar) ||
        m_cfg.shadowZFar <= 0.0f) return std::nullopt;
    const auto finite = [](const glm::dvec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    const glm::dvec3 direction(lb->lights[0].positionKind);
    const double directionLength = glm::length(direction);
    if (!finite(direction) || !std::isfinite(directionLength) || directionLength <= 0.0)
        return std::nullopt;
    const glm::dvec3 toLight = direction / directionLength;
    const bool completeCoverage = family.directionalCasterBounds &&
        validShadowCasterBounds(*family.directionalCasterBounds) &&
        (!family.planarReflectionPlane || std::isfinite(*family.planarReflectionPlane));
    const glm::dvec3 up = std::abs(toLight.y) > 0.99
        ? glm::dvec3(1.0, 0.0, 0.0) : glm::dvec3(0.0, 1.0, 0.0);
    // Rotation about the world origin: snapping here stays anchored when the
    // receiver moves, unlike snapping its centroid in a centroid-centered view.
    const glm::dmat4 lightRotation = glm::lookAt(glm::dvec3(0.0), -toLight, up);

    std::array<std::array<glm::dvec3, 4>, kMaxPresentationViews> rays{};
    std::array<std::array<glm::dvec3, 4>, kMaxPresentationViews> localRays{};
    std::array<glm::dmat3, kMaxPresentationViews> eyeInverseRotations{};
    std::array<math::vec3, kMaxPresentationViews> eyePositions{};
    std::array<math::vec3, kMaxPresentationViews> eyeForwards{};
    float familyNear = std::numeric_limits<float>::max();
    float familyFar = 0.0f;
    for (std::uint32_t eye = 0; eye < family.count; ++eye) {
        const FrameView& view = family.views[eye];
        const auto& p = view.unjitteredProjection;
        if (!view.sceneExtent.valid() || !finite(glm::dvec3(view.eye)) ||
            !std::isfinite(view.nearPlane) || !std::isfinite(view.farPlane) ||
            view.nearPlane <= 0.0f || view.farPlane <= view.nearPlane ||
            !std::isfinite(p[0][0]) || !std::isfinite(p[1][1]) ||
            !std::isfinite(p[2][0]) || !std::isfinite(p[2][1]) ||
            p[2][3] != -1.0f || p[3][3] != 0.0f ||
            p[0][0] == 0.0f || p[1][1] == 0.0f) return std::nullopt;
        familyNear = std::min(familyNear, view.nearPlane);
        familyFar = std::max(familyFar, view.farPlane);
        const glm::dmat3 inverseRotation = glm::transpose(glm::dmat3(view.view));
        eyeInverseRotations[eye] = inverseRotation;
        const glm::dvec3 forwardWorld = inverseRotation * glm::dvec3(0.0, 0.0, -1.0);
        const double forwardLen = glm::length(forwardWorld);
        if (!finite(forwardWorld) || !std::isfinite(forwardLen) || forwardLen <= 0.0)
            return std::nullopt;
        eyePositions[eye] = view.eye;
        eyeForwards[eye] = math::vec3(forwardWorld / forwardLen);
        // Renderer-prepared rigid perspective views have clip.w=-view.z.
        // A corner at view depth d is eye + d*ray. Unjittered projection plus
        // one internal pixel covers raster jitter without jittering the fit.
        for (std::uint32_t corner = 0; corner < 4U; ++corner) {
            const double x = (corner & 1U ? 1.0 : -1.0) *
                (1.0 + 2.0 / view.sceneExtent.width);
            const double y = (corner & 2U ? 1.0 : -1.0) *
                (1.0 + 2.0 / view.sceneExtent.height);
            localRays[eye][corner] = glm::dvec3(
                (x + p[2][0]) / p[0][0], (y + p[2][1]) / p[1][1], -1.0);
            rays[eye][corner] = inverseRotation * localRays[eye][corner];
            if (!finite(localRays[eye][corner]) || !finite(rays[eye][corner])) return std::nullopt;
        }
    }
    familyFar = std::min(familyFar, m_cfg.shadowZFar);
    if (familyFar <= familyNear) return std::nullopt;

    // Distant interleaving is not admitted until held images have graph state
    // and unchanged caster/content identity. Always refresh the admitted family today.
    const std::uint32_t activeCascades =
        std::clamp<std::uint32_t>(m_cfg.shadowCascadeCount, 1u, pbr::kNumShadowCascades);
    const std::uint32_t activeMask = ((1U << activeCascades) - 1U) & kAllCascadesMask;

    CascadeFrame candidate{};
    candidate.completeCasterCoverage = completeCoverage;
    candidate.splits = computeCascadeSplits(familyNear, familyFar);
    glm::dvec3 casterMin(std::numeric_limits<double>::max());
    glm::dvec3 casterMax(std::numeric_limits<double>::lowest());
    float sliceNear = familyNear;
    for (std::uint32_t cascade = 0; cascade < activeCascades; ++cascade) {
        const float sliceFar = candidate.splits[cascade];
        if (!std::isfinite(sliceFar) || sliceFar <= sliceNear) return std::nullopt;
        const double mapSize = m_cfg.shadowMapSize;
        double halfSpan = 0.0;
        double centerX = 0.0;
        double centerY = 0.0;
        double minZ = 0.0;
        double maxZ = 0.0;
        if (!family.planarReflectionPlane) {
            // Rotation-invariant bounding sphere fit around the stereo/mono frustum slice:
            // view-space slice geometry depends only on projection and depth limits, never on
            // HMD head orientation, keeping halfSpan / texel constant under 3-DOF rotation.
            std::array<glm::dvec3, kMaxPresentationViews> worldCenters{};
            std::array<double, kMaxPresentationViews> eyeRadii{};
            std::uint32_t activeEyes = 0;
            glm::dvec3 centerSum(0.0);
            for (std::uint32_t eye = 0; eye < family.count; ++eye) {
                const FrameView& view = family.views[eye];
                const double near = std::max(sliceNear, view.nearPlane);
                const double far = std::min(sliceFar, view.farPlane);
                if (far <= near) continue;
                glm::dvec2 xyMin(std::numeric_limits<double>::max());
                glm::dvec2 xyMax(std::numeric_limits<double>::lowest());
                for (const double depth : {near, far}) {
                    for (const auto& lr : localRays[eye]) {
                        const glm::dvec2 xy = depth * glm::dvec2(lr.x, lr.y);
                        xyMin = glm::min(xyMin, xy);
                        xyMax = glm::max(xyMax, xy);
                    }
                }
                const glm::dvec2 centerXY = 0.5 * (xyMin + xyMax);
                double rNearXY2 = 0.0;
                double rFarXY2 = 0.0;
                for (const auto& lr : localRays[eye]) {
                    const glm::dvec2 dNear = near * glm::dvec2(lr.x, lr.y) - centerXY;
                    const glm::dvec2 dFar = far * glm::dvec2(lr.x, lr.y) - centerXY;
                    rNearXY2 = std::max(rNearXY2, glm::dot(dNear, dNear));
                    rFarXY2 = std::max(rFarXY2, glm::dot(dFar, dFar));
                }
                const double depthCenter = std::clamp(
                    0.5 * (near + far) + (rFarXY2 - rNearXY2) / (2.0 * (far - near)),
                    near, far);
                const double eyeRadius = std::sqrt(std::max(
                    rNearXY2 + (depthCenter - near) * (depthCenter - near),
                    rFarXY2 + (far - depthCenter) * (far - depthCenter)));
                const glm::dvec3 localCenter(centerXY.x, centerXY.y, -depthCenter);
                const glm::dvec3 worldCenter =
                    glm::dvec3(view.eye) + eyeInverseRotations[eye] * localCenter;
                if (!finite(worldCenter) || !std::isfinite(eyeRadius)) return std::nullopt;
                worldCenters[activeEyes] = worldCenter;
                eyeRadii[activeEyes] = eyeRadius;
                centerSum += worldCenter;
                ++activeEyes;
            }
            if (activeEyes == 0) return std::nullopt;
            const glm::dvec3 sphereCenterWorld = centerSum / static_cast<double>(activeEyes);
            double sphereRadius = 0.0;
            for (std::uint32_t i = 0; i < activeEyes; ++i) {
                sphereRadius = std::max(
                    sphereRadius,
                    glm::length(worldCenters[i] - sphereCenterWorld) + eyeRadii[i]);
            }
            const glm::dvec3 sphereCenterLight(lightRotation * glm::dvec4(sphereCenterWorld, 1.0));
            if (!finite(sphereCenterLight) || !std::isfinite(sphereRadius) || sphereRadius <= 0.0)
                return std::nullopt;
            halfSpan = sphereRadius;
            // Leave a border for the shader's cascade split dithering.
            if (cascade > 0U) halfSpan *= 1.04;
            // Quantize halfSpan to 1/64 m so sub-ulp FP32 pose jitter in OpenXR eye positions
            // cannot perturb texel size.
            halfSpan = std::ceil(halfSpan * 64.0) / 64.0;
            centerX = sphereCenterLight.x;
            centerY = sphereCenterLight.y;
            minZ = sphereCenterLight.z - sphereRadius;
            maxZ = sphereCenterLight.z + sphereRadius;
        } else {
            glm::dvec3 minimum(std::numeric_limits<double>::max());
            glm::dvec3 maximum(std::numeric_limits<double>::lowest());
            bool hasReceivers = false;
            for (std::uint32_t eye = 0; eye < family.count; ++eye) {
                const FrameView& view = family.views[eye];
                const double near = std::max(sliceNear, view.nearPlane);
                const double far = std::min(sliceFar, view.farPlane);
                if (far <= near) continue;
                for (const double depth : {near, far}) {
                    for (const auto& ray : rays[eye]) {
                        const glm::dvec3 world = glm::dvec3(view.eye) + depth * ray;
                        const glm::dvec3 point(lightRotation * glm::dvec4(world, 1.0));
                        if (!finite(point)) return std::nullopt;
                        minimum = glm::min(minimum, point);
                        maximum = glm::max(maximum, point);
                        hasReceivers = true;
                        // The planar pass uses source VP * mirror for each
                        // actual eye; reflect the same frozen receiver corner.
                        if (completeCoverage && family.planarReflectionPlane &&
                            view.eye.y > *family.planarReflectionPlane) {
                            const auto reflected = reflectShadowReceiver(world, *family.planarReflectionPlane);
                            const glm::dvec3 reflectedPoint(lightRotation * glm::dvec4(reflected, 1.0));
                            if (!finite(reflectedPoint)) return std::nullopt;
                            minimum = glm::min(minimum, reflectedPoint);
                            maximum = glm::max(maximum, reflectedPoint);
                        }
                    }
                }
            }
            if (!hasReceivers) return std::nullopt;
            halfSpan = 0.5 * std::max(maximum.x - minimum.x, maximum.y - minimum.y);
            // Leave a border for the shader's cascade split dithering.
            if (cascade > 0U) halfSpan *= 1.04;
            centerX = 0.5 * (minimum.x + maximum.x);
            centerY = 0.5 * (minimum.y + maximum.y);
            minZ = minimum.z;
            maxZ = maximum.z;
        }
        // One texel of slack absorbs the <=half-texel center snap while keeping
        // every selected receiver corner inside the square projection.
        const double halfExtent = halfSpan * mapSize / (mapSize - 2.0);
        if (!std::isfinite(halfExtent) || halfExtent <= 0.0) return std::nullopt;
        const double texel = 2.0 * halfExtent / mapSize;
        const double snappedX = std::round(centerX / texel) * texel;
        const double snappedY = std::round(centerY / texel) * texel;
        const double depthSpan = maxZ - minZ;
        // Finite padding admits nearby off-camera casters already in the draw
        // list. It cannot recover instances discarded upstream by bridge LOD.
        const double depthPadding = std::max(halfExtent, 0.5 * depthSpan);
        double nearZ = maxZ + depthPadding;
        if (completeCoverage) {
            const auto fitted = shadowCasterNearZ(*family.directionalCasterBounds, toLight, minZ, maxZ, depthPadding);
            if (!fitted) return std::nullopt;
            nearZ = *fitted;
        }
        const double farDepth = nearZ - minZ + depthPadding;
        if (!std::isfinite(farDepth) || farDepth <= 0.0 ||
            std::max(halfExtent, farDepth) > std::numeric_limits<float>::max())
            return std::nullopt;
        glm::dmat4 lightView = lightRotation;
        lightView[3] = glm::dvec4(-snappedX, -snappedY, -nearZ, 1.0);
        const float h = completeCoverage ? std::nextafter(static_cast<float>(halfExtent),
            std::numeric_limits<float>::infinity()) : static_cast<float>(halfExtent);
        const float zFar = completeCoverage ? std::nextafter(static_cast<float>(farDepth),
            std::numeric_limits<float>::infinity()) : static_cast<float>(farDepth);
        const glm::dmat4 matrix = glm::dmat4(math::orthoVk(
            -h, h, -h, h, 0.0f, zFar)) * lightView;
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                const double value = matrix[column][row];
                if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
                    return std::nullopt;
                candidate.matrices[cascade][column][row] = static_cast<float>(value);
            }
        }
        // Reconstruct from the packed matrices actually used by rasterization,
        // so derivative coverage follows their finite clip volumes too.
        const glm::dmat4 packed(candidate.matrices[cascade]);
        const double determinant = glm::determinant(packed);
        if (!std::isfinite(determinant) || determinant == 0.0) return std::nullopt;
        const glm::dmat4 inverse = glm::inverse(packed);
        for (std::uint32_t corner = 0; corner < 8U; ++corner) {
            const glm::dvec4 world = inverse * glm::dvec4(
                corner & 1U ? 1.0 : -1.0, corner & 2U ? 1.0 : -1.0,
                corner & 4U ? 1.0 : 0.0, 1.0);
            if (!std::isfinite(world.w) || world.w == 0.0) return std::nullopt;
            const glm::dvec3 point = glm::dvec3(world) / world.w;
            if (!finite(point)) return std::nullopt;
            casterMin = glm::min(casterMin, point);
            casterMax = glm::max(casterMax, point);
        }
        sliceNear = sliceFar;
    }
    for (std::uint32_t cascade = activeCascades; cascade < pbr::kNumShadowCascades; ++cascade) {
        candidate.matrices[cascade] = candidate.matrices[activeCascades - 1U];
    }
    const glm::dvec3 center = 0.5 * (casterMin + casterMax);
    for (int component = 0; component < 3; ++component)
        if (!std::isfinite(center[component]) ||
            std::abs(center[component]) > std::numeric_limits<float>::max())
            return std::nullopt;
    candidate.casterBounds.center = math::vec3(center);
    // A sphere about the packed AABB center encloses all three clip volumes.
    // Include center packing error and round outward before publishing it.
    const double radius = (glm::length(0.5 * (casterMax - casterMin)) +
        glm::length(center - glm::dvec3(candidate.casterBounds.center))) *
        (1.0 + 32.0 * std::numeric_limits<float>::epsilon());
    if (!std::isfinite(radius) || radius <= 0.0 ||
        radius >= std::numeric_limits<float>::max()) return std::nullopt;
    candidate.casterBounds.radius = std::nextafter(static_cast<float>(radius),
        std::numeric_limits<float>::infinity());
    if (!std::isfinite(candidate.casterBounds.radius)) return std::nullopt;
    m_preparedCascadeMatrices = candidate.matrices;
    m_preparedCascadesValid = true;
    m_cascadeLightMatrices = candidate.matrices;
    m_cascadeLightMatricesValid = true;
    for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
        pbr::extractFrustumClipPlanes(
            m_cascadeLightMatrices[c], m_cascadeFrustumPlanes[c].data());
    }
    m_activeCascadeMask = activeMask;
    if (slotTrackable) {
        auto& pending = m_pendingSlots[frameIndex];
        pending.prepared = true;
        pending.completeCasterCoverage = completeCoverage;
        pending.activeMask = activeMask;
        pending.renderedMask = 0U;
        pending.targetGeneration = family.targetGeneration;
        pending.viewCount = family.count;
        pending.toLight = math::vec3(toLight);
        pending.eyes = eyePositions;
        pending.forwards = eyeForwards;
        pending.matrices = candidate.matrices;
    }
    return candidate;
}


void ShadowPass::registerResources(vk::RenderGraph& graph, std::uint32_t frameIndex) {
    // Shadows disabled → m_targets was never sized (initialize() only fills it
    // when shadowsEnabled; only m_atlases + the stub exist). Nothing to
    // register; ViewOrchestrator binds the stub views. Mirrors the
    // m_targets.empty() guard in cascadeView() (ShadowPass.h).
    if (m_targets.empty()) return;
    ShadowTarget& sh  = m_targets[frameIndex];
    ShadowAtlas&  atl = m_atlases[frameIndex];

    m_cascadeResourceIds.fill(vk::kInvalidResourceID);
    m_atlasResourceId = vk::kInvalidResourceID;
    for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
        if ((m_activeCascadeMask & (1U << c)) == 0U) continue;
        if (sh.cascades[c].image != VK_NULL_HANDLE) {
            m_cascadeResourceIds[c] = graph.registerImage(
                m_cascadeNames[c], sh.cascades[c].image, VK_IMAGE_ASPECT_DEPTH_BIT, 
                {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_DEPTH_BIT});
        }
    }

    if (atl.image != VK_NULL_HANDLE) {
        m_atlasResourceId = graph.registerImage(
            m_atlasName, atl.image, VK_IMAGE_ASPECT_DEPTH_BIT, 
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_DEPTH_BIT});
    }
}

void ShadowPass::assignShadowAtlasTiles(
        const pbr::LightSourceRegistry& reg,
        std::uint32_t lightSpan,
        pbr::GPULightBlock* ioPackedLights) {
    const bool owned = !m_targets.empty() && !m_atlases.empty() &&
        m_ownedAtlasSize == m_cfg.shadowAtlasSize &&
        std::all_of(m_atlases.begin(), m_atlases.end(), [](const ShadowAtlas& atlas) {
            return atlas.image != VK_NULL_HANDLE && atlas.view != VK_NULL_HANDLE;
        });
    m_shadowAtlasAdmission = admitShadowAtlasLights(reg, m_cfg, owned);
    m_shadowAtlasAdmissionDirty = false;

    if (!m_cfg.shadowsEnabled || m_cfg.shadowAtlasSize == 0) {
        m_shadowedLightCount = 0;
        m_shadowedLightMatrices.fill(math::mat4(1.0f));
        return;
    }
    m_shadowedLightCount = pbr::assignShadowAtlasTilesPack(
        reg,
        lightSpan,
        m_cfg.shadowCameraDistance,
        m_cfg.shadowOrthoHalfExtent,
        m_cfg.shadowZNear,
        m_cfg.shadowZFar,
        m_shadowedLightMatrices,
        ioPackedLights);
    for (std::uint32_t t = 0;
         t < m_shadowedLightCount && t < pbr::kMaxShadowedLights; ++t) {
        pbr::extractFrustumClipPlanes(
            m_shadowedLightMatrices[t], m_shadowedLightFrustumPlanes[t].data());
    }
}

void ShadowPass::assignShadowAtlasTiles(
        const pbr::LightSourceRegistry& reg,
        std::uint64_t lightsGeneration) {
    if (lightsGeneration && !m_shadowAtlasAdmissionDirty &&
        m_shadowAtlasLightsGeneration == lightsGeneration) return;
    const bool owned = !m_targets.empty() && !m_atlases.empty() &&
        m_ownedAtlasSize == m_cfg.shadowAtlasSize &&
        std::all_of(m_atlases.begin(), m_atlases.end(), [](const ShadowAtlas& atlas) {
            return atlas.image != VK_NULL_HANDLE && atlas.view != VK_NULL_HANDLE;
        });
    const auto candidate = admitShadowAtlasLights(reg, m_cfg, owned);
    m_shadowAtlasAdmission = candidate;
    m_shadowAtlasLightsGeneration = lightsGeneration;
    m_shadowAtlasAdmissionDirty = false;
    m_shadowedLightCount = m_shadowAtlasAdmission.selectedCount;
    m_shadowedLightMatrices = m_shadowAtlasAdmission.matrices;
    for (std::uint32_t t = 0;
         t < m_shadowedLightCount && t < pbr::kMaxShadowedLights; ++t) {
        pbr::extractFrustumClipPlanes(
            m_shadowedLightMatrices[t], m_shadowedLightFrustumPlanes[t].data());
    }
}

ShadowPass::ShadowPipelineChoice ShadowPass::shadowPipelineFor(
        bool doubleSided, bool alphaTested, bool compact, bool rigid32, bool affine64) const {
    if (affine64 && !compact) {
        const std::size_t slot =
            (rigid32 ? 4u : 0u) | (alphaTested ? 2u : 0u) | (doubleSided ? 1u : 0u);
        return {
            m_affine64ShadowPipelines[slot].get(),
            alphaTested,
        };
    }
    if (rigid32 && !compact) {
        const std::size_t slot = (alphaTested ? 2u : 0u) | (doubleSided ? 1u : 0u);
        return {
            m_rigid32ShadowPipelines[slot].get(),
            alphaTested,
        };
    }
    const auto bucket = FrameDrawIndex::shadowBucketFor({
        .doubleSided = doubleSided,
        .alphaTested = alphaTested,
        .compact = compact,
    });
    return {
        m_shadowPipelines[static_cast<std::size_t>(bucket)].get(),
        alphaTested,
    };
}

void ShadowPass::playbackShadowPass(VkCommandBuffer cmd,
                                    VkDescriptorSet viewSet,
                                    const FrameDrawIndex& drawIndex,
                                    std::uint32_t matrixIdx,
                                    std::uint32_t matrixSpace,
                                    const DrawBucketSource& drawSource,
                                    void* sharedBindingState) {
    // Reuse the 6 Gribb-Hartmann frustum clip planes precomputed once per frame
    // in `computeCascadeLightSpaceMatrices` / `assignShadowAtlasTiles` so
    // `MeshPass::recordIndexedDraws` can reject out-of-frustum shadow casters
    // without re-running `extractFrustumClipPlanes` during command recording.
    const math::vec4* activeFrustumPlanes = nullptr;
    if (matrixSpace == pbr::kShadowMatrixSpaceCascade &&
        m_cascadeLightMatricesValid &&
        matrixIdx < pbr::kNumShadowCascades) {
        activeFrustumPlanes = m_cascadeFrustumPlanes[matrixIdx].data();
    } else if (matrixSpace == pbr::kShadowMatrixSpaceAtlas &&
               matrixIdx < m_shadowedLightCount &&
               matrixIdx < pbr::kMaxShadowedLights) {
        activeFrustumPlanes = m_shadowedLightFrustumPlanes[matrixIdx].data();
    }

    // Preserve bound VBO/IBO/InstanceBuffer, viewSet (set = 0), materialSet
    // (set = 1), and 128B push constants across all 8 shadow buckets (and
    // across shadow-atlas tiles when caller-provided) within the same
    // dynamic-rendering scope.
    MeshPass::DrawBindingState localBindingState{};
    MeshPass::DrawBindingState* activeBindingState = sharedBindingState
        ? static_cast<MeshPass::DrawBindingState*>(sharedBindingState)
        : &localBindingState;

    // Shadow classification is shared with the frame index. Cascades and
    // atlas tiles replay only caster indices for their eight bounded pipeline
    // buckets instead of filtering the complete draw list for every light.
    // IMPORTANT: this function owns pipeline selection only. Viewport/scissor
    // are dynamic render-area state owned by the caller. In particular, atlas
    // playback must preserve the current tile rectangle while switching among
    // full/compact, single/double-sided, and alpha-tested pipeline variants.
    const bool singleCascadeShadow =
        (matrixSpace == pbr::kShadowMatrixSpaceCascade && m_activeCascadeMask == 1U);
    for (const FrameDrawIndex::ShadowBucket bucket :
         FrameDrawIndex::shadowBucketOrder()) {
        const auto key = FrameDrawIndex::shadowBucketKey(bucket);
        const auto bucketItems = drawIndex.shadowIndices(bucket);
        if (bucketItems.empty()) continue;

        const pbr::FrustumCullResult bucketCull = pbr::classifyBucketFrustum(
            drawIndex.shadowBucketBounds(bucket), activeFrustumPlanes);
        if (bucketCull == pbr::FrustumCullResult::Outside) continue;
        const math::vec4* itemFrustumPlanes =
            (bucketCull == pbr::FrustumCullResult::Inside) ? nullptr : activeFrustumPlanes;

        std::size_t cursor = 0;
        while (cursor < bucketItems.size()) {
            const auto& firstItem = drawSource.items[bucketItems[cursor]];
            const bool wantRigid32 = !key.compact && firstItem.rigid32Vertex;
            const bool wantAffine64 = !key.compact && firstItem.affine64Instance;
            std::size_t runLen = 1;
            while (cursor + runLen < bucketItems.size()) {
                const auto& nextItem = drawSource.items[bucketItems[cursor + runLen]];
                const bool nextRigid32 = !key.compact && nextItem.rigid32Vertex;
                const bool nextAffine64 = !key.compact && nextItem.affine64Instance;
                if (nextRigid32 != wantRigid32 || nextAffine64 != wantAffine64) break;
                ++runLen;
            }
            const ShadowPipelineChoice choice =
                shadowPipelineFor(key.doubleSided, key.alphaTested, key.compact,
                                  wantRigid32, wantAffine64);
            if (choice.pipeline) {
                const vk::Pipeline& pipeline = *choice.pipeline;
                drawSource.meshPass->recordIndexedDraws(
                    cmd, drawSource.items, bucketItems.subspan(cursor, runLen),
                    pipeline.layout(), choice.bindMaterial,
                    matrixIdx, matrixSpace, /*extraFeatureFlags=*/0u, drawSource.materials,
                    VK_NULL_HANDLE, 0, itemFrustumPlanes, &pipeline, viewSet,
                    activeBindingState, singleCascadeShadow);
            }
            cursor += runLen;
        }
    }
}

void ShadowPass::registerPasses(vk::RenderGraph& graph,
                                const vk::FrameContext& fc,
                                VkDescriptorSet viewSet,
                                const FrameDrawIndex& drawIndex,
                                bool rasterEnabled,
                                DrawBucketSource drawSource) {
    if (m_targets.empty()) return;  // shadows disabled — see registerResources
    if (!drawIndex.referencesItems(drawSource.items)) {
        throw std::invalid_argument("ShadowPass: draw index and frame items differ");
    }
    if (!drawSource.meshPass || !drawSource.materials) {
        throw std::invalid_argument("ShadowPass requires a complete mesh draw binding");
    }
    ShadowTarget& sh  = m_targets[fc.frameIndex];
    ShadowAtlas&  atl = m_atlases[fc.frameIndex];
    const FrameDrawIndex* frameDrawIndex = &drawIndex;

    for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
        if ((m_activeCascadeMask & (1U << c)) == 0U) continue;
        auto& cascade = sh.cascades[c];
        if (cascade.image == VK_NULL_HANDLE) continue;
        
        auto pass = graph.addPass(m_passCascadeNames[c]);

        if (!rasterEnabled) {
            // Keep descriptors/layouts ready without a depth raster scope.
            pass.write(m_cascadeNames[c], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT)
                .execute([](VkCommandBuffer){}).build();
            continue;
        }

        pass.write(m_cascadeNames[c], VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   VK_IMAGE_ASPECT_DEPTH_BIT)
            .imageExit(m_cascadeNames[c], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT);

        pass.execute([this, c, viewSet, frameDrawIndex, drawSource, cascade,
                      frameIndex = fc.frameIndex](VkCommandBuffer cmd) {
            VkClearValue dcShadow{}; dcShadow.depthStencil = { 1.0f, 0 };
            VkRenderingAttachmentInfo shadowAtt{};
            shadowAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            shadowAtt.imageView   = cascade.view;
            shadowAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            shadowAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
            shadowAtt.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
            shadowAtt.clearValue  = dcShadow;
            VkRenderingInfo riS{};
            riS.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
            riS.renderArea.extent    = { m_cfg.shadowMapSize, m_cfg.shadowMapSize };
            riS.layerCount           = 1;
            riS.colorAttachmentCount = 0;
            riS.pDepthAttachment     = &shadowAtt;
            vkCmdBeginRendering(cmd, &riS);
            vk::Pipeline::setViewportAndScissor(
                cmd, VkExtent2D{m_cfg.shadowMapSize, m_cfg.shadowMapSize});
            playbackShadowPass(cmd, viewSet, *frameDrawIndex, c,
                               pbr::kShadowMatrixSpaceCascade, drawSource);
            vkCmdEndRendering(cmd);
            noteRecordedCascade(frameIndex, c);
            transitionDepthToShaderRead(cmd, cascade.image,
                                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
        }).build();
    }

    const bool atlasActive = rasterEnabled &&
                             atl.image != VK_NULL_HANDLE && m_shadowedLightCount > 0;
    if (atl.image != VK_NULL_HANDLE) {
        auto pass = graph.addPass(m_passAtlasName);
        if (!atlasActive) {
            pass.write(m_atlasName, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT)
                .execute([](VkCommandBuffer){}).build();
        } else {
            pass.write(m_atlasName, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                       VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                       VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT)
                .imageExit(m_atlasName, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                           VK_IMAGE_ASPECT_DEPTH_BIT);

            pass.execute([this, viewSet, frameDrawIndex, drawSource, atl](VkCommandBuffer cmd) {
                VkClearValue dcAtlas{}; dcAtlas.depthStencil = { 1.0f, 0 };
                VkRenderingAttachmentInfo att{};
                att.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                att.imageView   = atl.view;
                att.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
                att.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
                att.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
                att.clearValue  = dcAtlas;
                VkRenderingInfo ri{};
                ri.sType             = VK_STRUCTURE_TYPE_RENDERING_INFO;
                ri.renderArea.extent = { m_cfg.shadowAtlasSize, m_cfg.shadowAtlasSize };
                ri.layerCount        = 1;
                ri.pDepthAttachment  = &att;
                vkCmdBeginRendering(cmd, &ri);
                const std::uint32_t tileSize = m_cfg.shadowAtlasSize / 2;
                MeshPass::DrawBindingState atlasBindingState{};
                for (std::uint32_t t = 0; t < m_shadowedLightCount; ++t) {
                    const std::uint32_t tx = t & 1u;
                    const std::uint32_t ty = (t >> 1u) & 1u;
                    const std::int32_t x = static_cast<std::int32_t>(tx * tileSize);
                    const std::int32_t y = static_cast<std::int32_t>(ty * tileSize);

                    vk::Pipeline::setViewportAndScissor(
                        cmd, VkExtent2D{tileSize, tileSize}, VkOffset2D{x, y});

                    playbackShadowPass(cmd, viewSet, *frameDrawIndex, t,
                                       pbr::kShadowMatrixSpaceAtlas, drawSource,
                                       &atlasBindingState);
                }
                vkCmdEndRendering(cmd);
                transitionDepthToShaderRead(
                    cmd, atl.image,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
            }).build();
        }
    }
}

}  // namespace mgfx
