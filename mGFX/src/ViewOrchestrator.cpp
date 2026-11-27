#include "mgfx/ViewOrchestrator.h"
#include "mgfx/Engine.h"
#include "ScenePass.h"
#include "LightCullingPass.h"
#include "SSCSPass.h"
#include "VRSPass.h"
#include "VolumetricFogPass.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/pbr/ViewUniformPacker.h"
#include "ShadowPass.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/XRSwapchain.h"
#include "mgfx/math/Projection.h"
#include "PostProcessPipeline.h"
#include "HDRPass.h"
#include "IBLPass.h"
#include <cstring>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <stdexcept>

namespace mgfx {

ViewOrchestrator::ViewOrchestrator(vk::Context* context) : m_context(context) {
    if (!m_context) {
        throw std::invalid_argument("ViewOrchestrator requires a Vulkan context");
    }
}

ViewOrchestrator::~ViewOrchestrator() {
    if (m_viewSetLayout && m_context) {
        vkDestroyDescriptorSetLayout(m_context->device().logical(), m_viewSetLayout, nullptr);
    }
}

void ViewOrchestrator::initialize() {
    auto& dev = m_context->device();
    m_viewSetLayout = vk::DescriptorSetLayoutBuilder()
        .addBinding(pbr::kAtmosphereBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)
        // COMPUTE on lights/view/cluster bindings: this per-view set is also
        // bound as set 0 by compute passes (light_cull.comp, sscs.comp,
        // volumetric_fog_inject.comp read lights/view/clusters). Stage flags
        // are a visibility contract, not a cost — omitting COMPUTE made
        // every such vkCreateComputePipelines call spec-invalid
        // (VUID-VkComputePipelineCreateInfo-layout-07988). The shadow atlas
        // (binding 7) also carries COMPUTE now: volumetric_fog_inject.comp
        // samples it to occlude froxels behind multi-light shadow casters.
        .addBinding(pbr::kLightsBinding,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(pbr::kClusterGridBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(pbr::kClusterIndicesBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(pbr::kViewBinding,       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(pbr::kShadowMapBinding,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT, pbr::kNumShadowCascades)
        .addBinding(pbr::kShadowAtlasBinding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(pbr::kOpaqueSceneMapBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
        .addBinding(pbr::kEnvIrradianceBinding,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
        .addBinding(pbr::kEnvRadianceBinding,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
        .addBinding(pbr::kJointBufferBinding,    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         VK_SHADER_STAGE_VERTEX_BIT)
        .addBinding(pbr::kContactShadowsBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
        .addBinding(pbr::kTemporalRigidBinding,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         VK_SHADER_STAGE_VERTEX_BIT)
        .addBinding(pbr::kOpaqueDepthMapBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
        .addBinding(pbr::kPlanarReflectionMapBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
        .addBinding(pbr::kPlanarReflectionParamsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)
        .addBinding(pbr::kWaterReceiverVerticesBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, kMaxWaterReceiverSurfaces)
        .addBinding(pbr::kWaterReceiverIndicesBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, kMaxWaterReceiverSurfaces)
        .addBinding(pbr::kFragmentShadingRateBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
        .build(dev.logical());
}

void ViewOrchestrator::allocate(uint32_t framesInFlight, vk::DescriptorAllocator* descriptorAllocator,
                                bool directOutput) {
    if (!descriptorAllocator || framesInFlight == 0) {
        throw std::invalid_argument("ViewOrchestrator::allocate requires descriptor allocator and frame slots");
    }
    m_framesInFlight = framesInFlight;
    const std::size_t slotCount = static_cast<std::size_t>(framesInFlight) * kMaxPresentationViews;
    m_viewSets.assign(slotCount, VK_NULL_HANDLE);
    m_translucentViewSets.assign(slotCount, VK_NULL_HANDLE);
    m_skyViewSets.assign(directOutput ? slotCount : 0, VK_NULL_HANDLE);
    m_boundViewHandles.assign(slotCount, BoundViewDescriptorHandles{});
    m_uploadedViewBlocks.assign(slotCount, pbr::ViewBlock{});
    m_uploadedViewBlockValid.assign(slotCount, false);
    m_receiverActive.assign(slotCount, false);
    m_planarReflectionActive.assign(slotCount, false);
    m_descriptorTargetGenerations.assign(framesInFlight, 0U);
    m_opaqueSceneSamplingActive.assign(framesInFlight, false);
    m_pendingTemporal.assign(slotCount, {});
    m_viewBuffers.clear();
    m_planarBuffers.clear();
    m_viewBuffers.reserve(slotCount);
    m_planarBuffers.reserve(slotCount);
    for (std::uint32_t i = 0; i < framesInFlight * kMaxPresentationViews; ++i) {
        m_viewBuffers.push_back(std::make_unique<vk::Buffer>(
            *m_context,
            sizeof(pbr::ViewBlock),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            vk::BufferLocation::HostVisible));
        m_planarBuffers.push_back(std::make_unique<vk::Buffer>(
            *m_context,
            sizeof(pbr::WaterViewParams),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            vk::BufferLocation::HostVisible));
        const pbr::WaterReceiverParams zero{math::vec4(0.f), math::uvec4(0u),
                                            math::uvec4(0u), math::vec4(0.f)};
        const pbr::WaterViewParams disabled{math::vec4(0.f), {zero, zero}};
        m_planarBuffers.back()->write(&disabled, sizeof(disabled));
        m_viewSets[i] = descriptorAllocator->allocate(m_viewSetLayout);
        m_translucentViewSets[i] = descriptorAllocator->allocate(m_viewSetLayout);
        if (directOutput) m_skyViewSets[i] = descriptorAllocator->allocate(m_viewSetLayout);
    }
}

void ViewOrchestrator::bindDescriptorSources(DescriptorSources sources, GenerationPolicy policy) {
    const bool direct = policy.presentationPath == PresentationPath::DirectForward;
    if (policy.presentationPath != PresentationPath::HdrComposite && !direct) {
        throw std::invalid_argument("ViewOrchestrator: unknown accepted presentation path");
    }
    // A direct generation has no post owner. Composite still requires the
    // complete owner, including when refraction itself is disabled. Never
    // accept a dummy HDR owner merely to populate an unconsumed descriptor.
    if (direct ? (sources.postPipeline || sources.opaqueSceneCaptureOwned)
               : (!sources.postPipeline || !sources.postPipeline->hdrPass())) {
        throw std::invalid_argument(
            "ViewOrchestrator: descriptor ownership disagrees with accepted presentation path");
    }
    auto completeForFrames = [this](auto span) {
        return m_framesInFlight != 0 && span.size() == m_framesInFlight &&
            std::all_of(span.begin(), span.end(), [](const auto& buffer) {
                return buffer != nullptr;
            });
    };
    if (!completeForFrames(sources.atmosphereBuffers) ||
        !completeForFrames(sources.lightsBuffers) ||
        !completeForFrames(sources.jointBuffers) ||
        !sources.shadowPass || !sources.iblPass ||
        !sources.scenePass || !sources.scenePass->lightCullingPass() ||
        !sources.blackStubHDR) {
        throw std::invalid_argument(
            "ViewOrchestrator descriptor sources must form one complete renderer generation");
    }
    if (direct ? (!completeForFrames(sources.backgroundAtmosphereBuffers) ||
                  m_skyViewSets.size() != m_viewSets.size())
               : !m_skyViewSets.empty()) {
        throw std::invalid_argument("ViewOrchestrator: incompatible background descriptor ownership");
    }
    if (sources.scenePass->directOutput() != direct) {
        throw std::invalid_argument(
            "ViewOrchestrator: scene owner disagrees with accepted presentation path");
    }
    m_sources = sources;
    m_policy = policy;
    m_sourcesBound = true;
}

void ViewOrchestrator::validate(std::vector<std::string>& failures) const {
    if (!m_sourcesBound) failures.emplace_back("View descriptor sources not bound");
    const std::uint32_t expectedSize = m_framesInFlight * kMaxPresentationViews;
    auto requireSize = [&](std::size_t got, const char* name) {
        if (got != expectedSize) {
            char buf[160];
            std::snprintf(buf, sizeof(buf), "%s sized to %zu, expected framesInFlight*kMaxPresentationViews (%u)", name, got, expectedSize);
            failures.emplace_back(buf);
        }
    };
    requireSize(m_viewSets.size(), "m_viewSets");
    requireSize(m_translucentViewSets.size(), "m_translucentViewSets");
    requireSize(m_viewBuffers.size(), "m_viewBuffers");
    requireSize(m_pendingTemporal.size(), "m_pendingTemporal");
    if (m_policy.presentationPath == PresentationPath::DirectForward)
        requireSize(m_skyViewSets.size(), "m_skyViewSets");
    if (m_descriptorTargetGenerations.size() != m_framesInFlight) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "m_descriptorTargetGenerations sized to %zu, expected framesInFlight (%u)",
                      m_descriptorTargetGenerations.size(),
                      m_framesInFlight);
        failures.emplace_back(buf);
    }
}

void ViewOrchestrator::updateDescriptorSets(std::uint64_t targetGeneration) {
    if (!m_sourcesBound) throw std::logic_error("View descriptor sources not bound");
    if (targetGeneration == 0U) throw std::invalid_argument("View descriptor target generation must be nonzero");
    if (m_descriptorTargetGenerations.size() != m_framesInFlight ||
        m_boundViewHandles.size() != static_cast<std::size_t>(m_framesInFlight) * kMaxPresentationViews)
        throw std::logic_error("View descriptor generation slots are unavailable");
    for (std::uint32_t frameIndex = 0; frameIndex < m_framesInFlight; ++frameIndex) {
        if (m_descriptorTargetGenerations[frameIndex] != targetGeneration) {
            for (std::uint32_t view = 0; view < kMaxPresentationViews; ++view)
                m_boundViewHandles[PresentationResourceKey{frameIndex, view}.index(m_framesInFlight)] = {};
        }
        updateDescriptorSetsForFrame(frameIndex);
        m_descriptorTargetGenerations[frameIndex] = targetGeneration;
    }
}

void ViewOrchestrator::ensureTargetGenerationForFrame(
        std::uint32_t frameIndex, std::uint64_t targetGeneration) noexcept {
    if (!m_sourcesBound || frameIndex >= m_framesInFlight || targetGeneration == 0U ||
        m_descriptorTargetGenerations.size() != m_framesInFlight) {
        return;
    }
    if (m_descriptorTargetGenerations[frameIndex] == targetGeneration) {
        return;
    }
    // Native handle bits may be recycled. A new generation must rewrite the
    // retired slot even when its descriptor cache compares numerically equal.
    for (std::uint32_t view = 0; view < kMaxPresentationViews; ++view)
        m_boundViewHandles[PresentationResourceKey{frameIndex, view}.index(m_framesInFlight)] = {};
    updateDescriptorSetsForFrame(frameIndex);
    m_descriptorTargetGenerations[frameIndex] = targetGeneration;
}

void ViewOrchestrator::rebindJointBuffer(std::uint32_t frameIndex) noexcept {
    if (!m_sourcesBound || frameIndex >= m_framesInFlight) return;
    for (std::uint32_t view = 0; view < kMaxPresentationViews; ++view) {
        const auto idx = PresentationResourceKey{frameIndex, view}.index(m_framesInFlight);
        if (idx < m_boundViewHandles.size()) {
            m_boundViewHandles[idx] = {};
        }
    }
    updateDescriptorSetsForFrame(frameIndex);
}

void ViewOrchestrator::updateDescriptorSetsForFrame(std::uint32_t frameIndex) noexcept {
    if (frameIndex >= m_framesInFlight || !m_sourcesBound) return;
    const bool hadOpaqueSceneSampling = frameIndex < m_opaqueSceneSamplingActive.size() &&
        m_opaqueSceneSamplingActive[frameIndex];
    auto dev = m_context->device().logical();

    ShadowPass* shadowPass = m_sources.shadowPass;
    IBLPass* iblPass = m_sources.iblPass;
    ScenePass* scenePass = m_sources.scenePass;
    vk::Image* blackStubHDR = m_sources.blackStubHDR;
    const bool shadowAtlasOwned = m_sources.shadowAtlasOwned;
    const bool bakedEnvironmentAmbient = m_sources.bakedEnvironmentAmbient;

    if (!shadowPass || !iblPass || !blackStubHDR) return;
    if (frameIndex < m_opaqueSceneSamplingActive.size()) {
        m_opaqueSceneSamplingActive[frameIndex] = false;
    }

    for (std::uint32_t viewSlot = 0; viewSlot < kMaxPresentationViews; ++viewSlot) {
        const std::uint32_t frameIdx = frameIndex;
        const std::uint32_t i = frameIdx * kMaxPresentationViews + viewSlot;

        vk::Buffer* atmosBuf = m_sources.atmosphereBuffers[frameIdx].get();
        vk::Buffer* lightsBuf = m_sources.lightsBuffers[frameIdx].get();
        vk::Buffer* jointBuf = m_sources.jointBuffers[frameIdx].get();
        vk::Buffer* temporalRigidBuf = nullptr;
        if (m_sources.temporalRigidBuffers.size() == m_framesInFlight) {
            temporalRigidBuf = m_sources.temporalRigidBuffers[frameIdx].get();
        }
        if (!temporalRigidBuf) {
            temporalRigidBuf = jointBuf;
        }

        VkDescriptorBufferInfo aBI{};
        aBI.buffer = atmosBuf->handle(); aBI.range = sizeof(pbr::AtmosphereBlock);
        VkDescriptorBufferInfo lBI{};
        lBI.buffer = lightsBuf->handle(); lBI.range = sizeof(pbr::LightsBlock);
        VkDescriptorBufferInfo vBI{};
        vBI.buffer = viewBuffer(frameIdx, viewSlot)->handle(); vBI.range = sizeof(pbr::ViewBlock);

        std::array<VkDescriptorImageInfo, pbr::kNumShadowCascades> sIIs{};
        for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
            sIIs[c].sampler     = shadowPass->sampler();
            sIIs[c].imageView   = shadowPass->cascadeView(frameIdx, c);
            sIIs[c].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        VkDescriptorImageInfo aII{};
        aII.sampler     = shadowPass->sampler();
        aII.imageView   = shadowAtlasOwned
                            ? shadowPass->atlasView(frameIdx)
                            : shadowPass->depthStubView();
        aII.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        const VkDescriptorImageInfo sceneStub = blackStubHDR->descriptorInfo();

        VkDescriptorImageInfo iiEnvIrr{};
        VkDescriptorImageInfo iiEnvRad{};
        const bool envCubesLive = bakedEnvironmentAmbient
                                   && iblPass->irradianceView() != VK_NULL_HANDLE
                                   && iblPass->radianceView()   != VK_NULL_HANDLE;
        iiEnvIrr.sampler     = iblPass->sampler();
        iiEnvIrr.imageView   = envCubesLive ? iblPass->irradianceView()
                                            : iblPass->stubView();
        iiEnvIrr.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        iiEnvRad.sampler     = iblPass->sampler();
        iiEnvRad.imageView   = envCubesLive ? iblPass->radianceView()
                                            : iblPass->stubView();
        iiEnvRad.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkDescriptorImageInfo sscsII{};
        if (scenePass && scenePass->sscsPass() &&
            scenePass->sscsPass()->getMaskView(frameIdx, viewSlot) != VK_NULL_HANDLE) {
            sscsII.sampler     = scenePass->sscsPass()->sampler();
            sscsII.imageView   = scenePass->sscsPass()->getMaskView(frameIdx, viewSlot);
            sscsII.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        } else {
            sscsII.sampler     = shadowPass->atlasStub()->sampler();
            sscsII.imageView   = shadowPass->atlasStub()->view();
            sscsII.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        VkDescriptorImageInfo vrsII{};
        // Reserved sampled binding: the VRS rate image is not a sampled image.
        vrsII.sampler     = shadowPass->atlasStub()->sampler();
        vrsII.imageView   = shadowPass->atlasStub()->view();
        vrsII.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        const bool clustersReady = scenePass != nullptr && scenePass->lightCullingPass() != nullptr;
        VkDescriptorBufferInfo cgBI{};
        VkDescriptorBufferInfo ciBI{};
        if (clustersReady) {
            const PresentationResourceKey clusterKey{frameIdx, viewSlot};
            cgBI.buffer = scenePass->lightCullingPass()->clusterGridBuffer(clusterKey);
            cgBI.range = scenePass->lightCullingPass()->clusterGridRange();
            ciBI.buffer = scenePass->lightCullingPass()->clusterIndicesBuffer(clusterKey);
            ciBI.range = scenePass->lightCullingPass()->clusterIndicesRange();
        }

        VkDescriptorBufferInfo jointBI{};
        jointBI.buffer = jointBuf->handle();
        jointBI.offset = 0;
        jointBI.range  = VK_WHOLE_SIZE;

        VkDescriptorBufferInfo temporalRigidBI{};
        temporalRigidBI.buffer = temporalRigidBuf->handle();
        temporalRigidBI.offset = 0;
        temporalRigidBI.range = VK_WHOLE_SIZE;

        VkDescriptorBufferInfo planarBI{};
        planarBI.buffer = m_planarBuffers[i]->handle();
        planarBI.range = sizeof(pbr::WaterViewParams);
        const bool hadReceivers = m_receiverActive[i];
        const pbr::WaterReceiverParams zero{math::vec4(0.f), math::uvec4(0u),
                                            math::uvec4(0u), math::vec4(0.f)};
        const std::array<pbr::WaterReceiverParams, kMaxWaterReceiverSurfaces> disabledReceivers{zero, zero};
        m_planarBuffers[i]->write(disabledReceivers.data(), sizeof(disabledReceivers), offsetof(pbr::WaterViewParams, receivers));
        m_receiverActive[i] = false;
        const std::array<VkDescriptorBufferInfo, kMaxWaterReceiverSurfaces> receiverStub{lBI, lBI};

        const VkDescriptorSet dstSet = viewSet(frameIdx, viewSlot);
        const VkDescriptorSet transSet = i < m_translucentViewSets.size() ? m_translucentViewSets[i] : VK_NULL_HANDLE;
        BoundViewDescriptorHandles candidate{};
        candidate.dstSet = dstSet;
        candidate.translucentSet = transSet;
        if (!m_skyViewSets.empty()) {
            candidate.skySet = m_skyViewSets[i];
            candidate.backgroundAtmosphereBuffer = m_sources.backgroundAtmosphereBuffers[frameIdx]->handle();
        }
        candidate.atmosphereBuffer = aBI.buffer;
        candidate.lightsBuffer = lBI.buffer;
        candidate.viewBuffer = vBI.buffer;
        candidate.jointBuffer = jointBI.buffer;
        candidate.temporalRigidBuffer = temporalRigidBI.buffer;
        candidate.planarBuffer = planarBI.buffer;
        candidate.clusterGridBuffer = cgBI.buffer;
        candidate.clusterGridRange = cgBI.range;
        candidate.clusterIndicesBuffer = ciBI.buffer;
        candidate.clusterIndicesRange = ciBI.range;
        candidate.shadowSampler = shadowPass->sampler();
        for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
            candidate.cascadeViews[c] = sIIs[c].imageView;
        }
        candidate.shadowAtlasView = aII.imageView;
        candidate.opaqueSceneSampler = sceneStub.sampler;
        candidate.opaqueSceneView = sceneStub.imageView;
        candidate.envSampler = iiEnvIrr.sampler;
        candidate.envIrradianceView = iiEnvIrr.imageView;
        candidate.envRadianceView = iiEnvRad.imageView;
        candidate.sscsSampler = sscsII.sampler;
        candidate.sscsView = sscsII.imageView;
        candidate.vrsSampler = vrsII.sampler;
        candidate.vrsView = vrsII.imageView;
        candidate.vrsLayout = vrsII.imageLayout;

        if (!hadReceivers && !hadOpaqueSceneSampling && i < m_boundViewHandles.size() &&
            m_boundViewHandles[i] == candidate &&
            dstSet != VK_NULL_HANDLE) {
            continue;
        }

        const math::vec4 scalarDepth{0.f};
        m_planarBuffers[i]->write(&scalarDepth, sizeof(scalarDepth),
                                 offsetof(pbr::WaterViewParams, opticalDepth));

        VkWriteDescriptorSet w[19]{};
        for (auto& wi : w) wi.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = dstSet; w[0].dstBinding = pbr::kAtmosphereBinding;
        w[0].descriptorCount = 1;    w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[0].pBufferInfo = &aBI;
        w[1].dstSet = dstSet; w[1].dstBinding = pbr::kLightsBinding;
        w[1].descriptorCount = 1;    w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[1].pBufferInfo = &lBI;
        w[2].dstSet = dstSet; w[2].dstBinding = pbr::kViewBinding;
        w[2].descriptorCount = 1;    w[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[2].pBufferInfo = &vBI;
        w[3].dstSet = dstSet; w[3].dstBinding = pbr::kShadowMapBinding;
        w[3].descriptorCount = pbr::kNumShadowCascades;
        w[3].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[3].pImageInfo      = sIIs.data();
        w[4].dstSet = dstSet; w[4].dstBinding = pbr::kShadowAtlasBinding;
        w[4].descriptorCount = 1;
        w[4].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[4].pImageInfo      = &aII;
        w[5].dstSet = dstSet; w[5].dstBinding = pbr::kOpaqueSceneMapBinding;
        w[5].descriptorCount = 1;
        w[5].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        // The capture is not produced until after opaque rendering. Only the
        // separately admitted translucent set may ever sample that image.
        w[5].pImageInfo      = &sceneStub;
        w[6].dstSet = dstSet; w[6].dstBinding = pbr::kEnvIrradianceBinding;
        w[6].descriptorCount = 1;
        w[6].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[6].pImageInfo      = &iiEnvIrr;
        w[7].dstSet = dstSet; w[7].dstBinding = pbr::kEnvRadianceBinding;
        w[7].descriptorCount = 1;
        w[7].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[7].pImageInfo      = &iiEnvRad;
        w[8].dstSet = dstSet; w[8].dstBinding = pbr::kJointBufferBinding;
        w[8].descriptorCount = 1;
        w[8].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[8].pBufferInfo     = &jointBI;
        w[9].dstSet = dstSet; w[9].dstBinding = pbr::kClusterGridBinding;
        w[9].descriptorCount = 1;    w[9].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[9].pBufferInfo = &cgBI;
        w[10].dstSet = dstSet; w[10].dstBinding = pbr::kClusterIndicesBinding;
        w[10].descriptorCount = 1;   w[10].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[10].pBufferInfo = &ciBI;
        w[11].dstSet = dstSet; w[11].dstBinding = pbr::kContactShadowsBinding;
        w[11].descriptorCount = 1;
        w[11].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[11].pImageInfo      = &sscsII;
        w[12].dstSet = dstSet; w[12].dstBinding = pbr::kTemporalRigidBinding;
        w[12].descriptorCount = 1;
        w[12].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[12].pBufferInfo     = &temporalRigidBI;
        w[13].dstSet = dstSet; w[13].dstBinding = pbr::kOpaqueDepthMapBinding;
        w[13].descriptorCount = 1;
        w[13].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[13].pImageInfo      = &sceneStub;
        w[14].dstSet = dstSet; w[14].dstBinding = pbr::kPlanarReflectionMapBinding;
        w[14].descriptorCount = 1;
        w[14].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[14].pImageInfo      = &sceneStub;
        w[15].dstSet = dstSet; w[15].dstBinding = pbr::kPlanarReflectionParamsBinding;
        w[15].descriptorCount = 1;
        w[15].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[15].pBufferInfo     = &planarBI;
        w[16].dstSet = dstSet; w[16].dstBinding = pbr::kWaterReceiverVerticesBinding;
        w[16].descriptorCount = kMaxWaterReceiverSurfaces;
        w[16].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[16].pBufferInfo     = receiverStub.data();
        w[17] = w[16];
        w[17].dstBinding = pbr::kWaterReceiverIndicesBinding;
        w[18].dstSet = dstSet; w[18].dstBinding = pbr::kFragmentShadingRateBinding;
        w[18].descriptorCount = 1;
        w[18].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[18].pImageInfo      = &vrsII;

        uint32_t writeCount = 19;
        if (!clustersReady) {
            w[9]  = w[11];
            w[10] = w[12];
            w[11] = w[13];
            w[12] = w[14];
            w[13] = w[15];
            w[14] = w[16];
            w[15] = w[17];
            w[16] = w[18];
            writeCount = 17;
        }
        vkUpdateDescriptorSets(dev, writeCount, w, 0, nullptr);
        m_planarReflectionActive[i] = false;
        if (transSet != VK_NULL_HANDLE) {
            for (uint32_t j = 0; j < writeCount; ++j) {
                w[j].dstSet = transSet;
            }
            vkUpdateDescriptorSets(dev, writeCount, w, 0, nullptr);
        }
        if (candidate.skySet != VK_NULL_HANDLE) {
            // Same complete view ABI and camera UBO, different atmosphere only.
            // Do not weaken mesh's zero/stub ambient policy to render the sky.
            aBI.buffer = candidate.backgroundAtmosphereBuffer;
            for (uint32_t j = 0; j < writeCount; ++j) w[j].dstSet = candidate.skySet;
            vkUpdateDescriptorSets(dev, writeCount, w, 0, nullptr);
        }
        if (i < m_boundViewHandles.size()) {
            m_boundViewHandles[i] = candidate;
        }
    }
}

void ViewOrchestrator::setOpaqueSceneSampling(std::uint32_t frameIndex, bool admitted) noexcept {
    if (!m_sourcesBound || frameIndex >= m_framesInFlight || frameIndex >= m_opaqueSceneSamplingActive.size()) return;
    PostProcessPipeline* postPipeline = m_sources.postPipeline;
    vk::Image* blackStubHDR = m_sources.blackStubHDR;
    if (!blackStubHDR) return;
    auto* hdr = postPipeline ? postPipeline->hdrPass() : nullptr;
    admitted = admitted && hdr && hdr->opaqueSceneTargetsAllocated() &&
        hdr->refractionRuntimeResourcesAvailable();
    if (m_opaqueSceneSamplingActive[frameIndex] == admitted) return;
    for (std::uint32_t view = 0; view < kMaxPresentationViews; ++view) {
        auto color = blackStubHDR->descriptorInfo();
        auto depth = color;
        math::vec4 opticalDepth{0.f};
        if (admitted && view < hdr->targetShape().viewCount && hdr->opaqueViewActive(view)) {
            color = {hdr->opaqueSceneSampler(), hdr->opaqueSceneTarget(frameIndex, view).view,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const bool interval = hdr->config().samples == VK_SAMPLE_COUNT_4_BIT;
            depth = {hdr->depthSampler(), hdr->opaqueDepthTarget(frameIndex, view).view,
                     interval ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                              : VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
            opticalDepth.x = static_cast<float>(interval
                ? OpaqueDepthEncoding::SampleInterval : OpaqueDepthEncoding::Scalar);
        }
        const auto slot = PresentationResourceKey{frameIndex, view}.index(m_framesInFlight);
        m_planarBuffers[slot]->write(&opticalDepth, sizeof(opticalDepth),
                                    offsetof(pbr::WaterViewParams, opticalDepth));
        std::array<VkWriteDescriptorSet, 2> writes{};
        for (auto& write : writes) {
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = translucentViewSet(frameIndex, view);
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        }
        writes[0].dstBinding = pbr::kOpaqueSceneMapBinding;
        writes[0].pImageInfo = &color;
        writes[1].dstBinding = pbr::kOpaqueDepthMapBinding;
        writes[1].pImageInfo = &depth;
        vkUpdateDescriptorSets(m_context->device().logical(),
                               static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }
    m_opaqueSceneSamplingActive[frameIndex] = admitted;
}

void ViewOrchestrator::setPlanarReflection(uint32_t frameIndex, uint32_t viewSlot,
        VkImageView image, VkSampler sampler, const math::vec4& params) {
    if (!m_sourcesBound) throw std::logic_error("View descriptor sources not bound");
    const auto i = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    const bool enabled = image != VK_NULL_HANDLE && sampler != VK_NULL_HANDLE &&
        std::isfinite(params.x) && params.z > 0.f && params.w > 0.f;
    if (!enabled && !m_planarReflectionActive.at(i)) return;
    const auto effectiveParams = enabled ? params : math::vec4(0.f);
    m_planarBuffers.at(i)->write(&effectiveParams, sizeof(effectiveParams));
    vk::Image* blackStubHDR = m_sources.blackStubHDR;
    VkDescriptorImageInfo info{};
    if (!enabled)
        info = blackStubHDR->descriptorInfo();
    else
        info = VkDescriptorImageInfo{sampler, image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = m_translucentViewSets[i];
    write.dstBinding = pbr::kPlanarReflectionMapBinding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(m_context->device().logical(), 1, &write, 0, nullptr);
    m_planarReflectionActive[i] = enabled;
}

void ViewOrchestrator::setWaterReceivers(Engine& authority, uint32_t frameIndex, uint32_t viewSlot,
        const WaterReceiverSurfaces& surfaces) {
    if (!m_sourcesBound) throw std::logic_error("View descriptor sources not bound");
    if (authority.viewOrchestrator() != this || !authority.frameLoop().frameActive() ||
        authority.activeFrameIndex() != frameIndex)
        throw std::invalid_argument("ViewOrchestrator: receiver update requires the active frame slot");
    const auto i = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    auto& buffer = m_planarBuffers.at(i);
    vk::Buffer* lightsBuf = frameIndex < m_sources.lightsBuffers.size()
        ? m_sources.lightsBuffers[frameIndex].get() : nullptr;
    if (!lightsBuf) throw std::runtime_error("ViewOrchestrator: missing receiver light buffer");
    const VkDescriptorBufferInfo stub{lightsBuf->handle(), 0, sizeof(pbr::LightsBlock)};
    std::array<VkDescriptorBufferInfo, kMaxWaterReceiverSurfaces> vertices{stub, stub};
    std::array<VkDescriptorBufferInfo, kMaxWaterReceiverSurfaces> indices{stub, stub};
    const pbr::WaterReceiverParams zero{math::vec4(0.f), math::uvec4(0u),
                                        math::uvec4(0u), math::vec4(0.f)};
    std::array<pbr::WaterReceiverParams, kMaxWaterReceiverSurfaces> params{zero, zero};
    const auto& limits = m_context->device().properties().limits;
    const auto acceptableBinding = [&](const VkDescriptorBufferInfo& b, std::uint64_t needed) {
        const auto alignment = std::max<VkDeviceSize>(1, limits.minStorageBufferOffsetAlignment);
        return b.buffer != VK_NULL_HANDLE && b.offset % alignment == 0 &&
               b.range != VK_WHOLE_SIZE && b.range >= needed &&
               b.range <= limits.maxStorageBufferRange;
    };
    for (std::size_t n = 0; n < surfaces.size(); ++n) {
        const auto& s = surfaces[n];
        if (!s.vertices.validFor(authority) || !s.indices.validFor(authority) ||
            s.nx < 2 || s.nz < 2 || (s.indicesPerCell != 6 && s.indicesPerCell != 12)) continue;
        const std::uint64_t gridVertices = std::uint64_t(s.nx) * s.nz;
        const std::uint64_t cells = std::uint64_t(s.nx - 1) * (s.nz - 1);
        if (gridVertices > s.vertexCount || cells > s.indexCount / s.indicesPerCell ||
            !std::isfinite(s.grid.x) || !std::isfinite(s.grid.y) ||
            !std::isfinite(s.grid.z) || !std::isfinite(s.grid.w) ||
            s.grid.z <= 0.f || s.grid.w <= 0.f ||
            !std::isfinite(s.grid.x + s.grid.z * float(s.nx - 1)) ||
            !std::isfinite(s.grid.y + s.grid.w * float(s.nz - 1)) ||
            !std::isfinite(s.extinctionPerMetre.x) || !std::isfinite(s.extinctionPerMetre.y) ||
            !std::isfinite(s.extinctionPerMetre.z) || s.extinctionPerMetre.x < 0.f ||
            s.extinctionPerMetre.y < 0.f || s.extinctionPerMetre.z < 0.f ||
            !waterReceiverIorSupported(s.ior) || !waterReceiverHasExtinction(s)) continue;
        const auto vertexBinding = s.vertices.binding();
        const auto indexBinding = s.indices.binding();
        if (!acceptableBinding(vertexBinding, std::uint64_t(s.vertexCount) * 12u * sizeof(std::uint32_t)) ||
            !acceptableBinding(indexBinding, std::uint64_t(s.indexCount) * sizeof(std::uint32_t))) continue;
        vertices[n] = vertexBinding;
        indices[n] = indexBinding;
        params[n].grid = s.grid;
        params[n].extent = math::uvec4(s.nx, s.nz, s.indicesPerCell, 1u);
        params[n].counts = math::uvec4(s.vertexCount, s.indexCount, 0u, 0u);
        params[n].extinction = math::vec4(s.extinctionPerMetre, s.ior);
    }
    const bool anyEnabled = params[0].extent.w != 0u || params[1].extent.w != 0u;
    if (!anyEnabled && !m_receiverActive.at(i)) return;
    buffer->write(params.data(), sizeof(params), offsetof(pbr::WaterViewParams, receivers));
    VkWriteDescriptorSet writes[4]{};
    for (std::size_t n = 0; n < 4; ++n) {
        auto& w = writes[n];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = n < 2 ? m_viewSets[i] : m_translucentViewSets[i];
        w.dstBinding = n % 2 == 0 ? pbr::kWaterReceiverVerticesBinding : pbr::kWaterReceiverIndicesBinding;
        w.descriptorCount = kMaxWaterReceiverSurfaces;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = n % 2 == 0 ? vertices.data() : indices.data();
    }
    vkUpdateDescriptorSets(m_context->device().logical(), 4, writes, 0, nullptr);
    m_receiverActive[i] = anyEnabled;
}

FrameView ViewOrchestrator::prepareView(
        const Camera& cam, std::uint64_t renderSequence,
        PresentationExtent sceneExtent, PresentationExtent outputExtent,
        const vk::XRSwapchain::ViewPose* xrPose, bool taaEnabled) const {
    if (!sceneExtent.valid() || !outputExtent.valid() || renderSequence == 0) {
        throw std::invalid_argument("ViewOrchestrator: invalid view extent or render sequence");
    }
    const float aspect = static_cast<float>(outputExtent.width) /
                         static_cast<float>(outputExtent.height);
    const math::vec2 jitter = taaEnabled
        ? pbr::computeHaltonJitter(static_cast<std::uint32_t>((renderSequence - 1U) % 8U),
                                   sceneExtent.width, sceneExtent.height)
        : math::vec2(0.0f);
    const auto resolve = [&](math::vec2 offset) {
        return xrPose
            ? pbr::resolveXrPoseViewMatrices(xrPose->fov, xrPose->orientation,
                  xrPose->position, cam.znear, cam.zfar, offset)
            : pbr::resolveCameraViewMatrices(cam, aspect, offset);
    };
    const auto unjittered = resolve(math::vec2(0.0f));
    const auto matrices = taaEnabled ? resolve(jitter) : unjittered;
    if (!pbr::isMat4Finite(matrices.view) || !pbr::isMat4Finite(matrices.projection) ||
        !pbr::isMat4Finite(matrices.viewProjection) ||
        !pbr::isMat4Finite(matrices.invViewProjection)) {
        throw std::invalid_argument("ViewOrchestrator: nonfinite view transform");
    }
    FrameView prepared{};
    prepared.eye = matrices.eyePos;
    prepared.view = matrices.view;
    prepared.unjitteredProjection = unjittered.projection;
    prepared.projection = matrices.projection;
    prepared.viewProjection = matrices.viewProjection;
    prepared.inverseViewProjection = matrices.invViewProjection;
    prepared.jitter = jitter;
    prepared.sceneExtent = sceneExtent;
    prepared.outputExtent = outputExtent;
    prepared.nearPlane = matrices.projectionClipPlanes.x;
    prepared.farPlane = matrices.projectionClipPlanes.y;
    return prepared;
}

ViewOrchestrator::ViewSnapshot ViewOrchestrator::writeViewUBO(
        const vk::FrameContext& fc, const FrameViews& family,
        uint32_t viewSlot, const FrameInputs& frameInputs,
        const math::vec4& deformation, float gustStrength,
        std::uint64_t temporalViewEpoch, bool historyEnabled,
        std::uint64_t meshGeneration) {
    if (family.count == 0U || family.count > kMaxPresentationViews ||
        viewSlot >= family.count || fc.frameIndex >= m_framesInFlight ||
        !family.views[viewSlot].sceneExtent.valid() ||
        !family.views[viewSlot].outputExtent.valid() ||
        family.renderSequence == 0 || family.targetGeneration == 0) {
        throw std::runtime_error("ViewOrchestrator: invalid view or temporal identity");
    }
    const std::size_t slotIdx = temporalKey(fc.frameIndex, viewSlot);
    if (slotIdx >= m_viewBuffers.size() || !m_viewBuffers[slotIdx] ||
        !m_viewBuffers[slotIdx]->mapped() || slotIdx >= m_pendingTemporal.size()) {
        throw std::runtime_error("ViewOrchestrator: unavailable view buffer or temporal slot");
    }
    const FrameView& view = family.views[viewSlot];
    const TemporalViewState& committed = m_committedTemporal[viewSlot];
    const bool requireEpoch = temporalViewEpoch != 0 || committed.viewEpoch != 0;
    const bool historyValid = historyEnabled && committed.layout == family.layout &&
        committed.viewCount == family.count && validTemporalViewPredecessor(
        committed.valid, committed.renderSequence, committed.targetGeneration, committed.viewEpoch,
        family.renderSequence, family.targetGeneration, temporalViewEpoch, requireEpoch,
        committed.meshGeneration, meshGeneration);

    // Until an upstream owner supplies family cascades, retain the production
    // shared primary/stereo shadow-camera calculation and eye-0 ordering.
    if (family.shadows) {
        m_cachedSplits = family.shadows->splits;
        m_cachedCascadeMats = family.shadows->matrices;
    } else if (viewSlot == 0) {
        if (m_policy.cascadedShadows && m_sources.shadowPass) {
            if (!frameInputs.lightsBlock || !frameInputs.shadowCamera) {
                throw std::runtime_error("ViewOrchestrator requires frame lights and primary shadow camera");
            }
            const Camera& cam = *frameInputs.shadowCamera;
            const float aspect = static_cast<float>(view.outputExtent.width) /
                                 static_cast<float>(view.outputExtent.height);
            const float camFarClamped = std::min(cam.zfar, m_policy.shadowZFar);
            m_cachedSplits = m_sources.shadowPass->computeCascadeSplits(cam.znear, camFarClamped);
            float shadowAspect = aspect;
            const auto* primary = frameInputs.primaryXrPose;
            const auto* secondary = frameInputs.secondaryXrPose;
            const Camera shadowCam = primary
                ? (secondary
                    ? pbr::resolveXrStereoShadowCamera(cam,
                        primary->fov, primary->orientation, primary->position,
                        secondary->fov, secondary->orientation, secondary->position,
                        aspect, &shadowAspect)
                    : pbr::resolveXrPoseShadowCamera(cam, primary->fov,
                        primary->orientation, primary->position, aspect, &shadowAspect))
                : cam;
            const auto matrices = m_sources.shadowPass->computeCascadeLightSpaceMatrices(
                frameInputs.lightsBlock, shadowCam, shadowAspect);
            for (std::uint32_t i = 0; i < pbr::kNumShadowCascades; ++i)
                m_cachedCascadeMats[i] = matrices[i];
        } else {
            m_cachedSplits = math::vec3(0.0f);
            m_cachedCascadeMats.fill(pbr::outOfFrustumLightSpaceMatrix());
        }
    }
    static const std::array<math::mat4, pbr::kMaxShadowedLights> kIdentityShadowLightMatrices{
        math::mat4(1.0f), math::mat4(1.0f), math::mat4(1.0f), math::mat4(1.0f)};
    const auto& shadowLightMatrices = m_sources.shadowPass
        ? m_sources.shadowPass->shadowedLightMatrices() : kIdentityShadowLightMatrices;
    const pbr::ResolvedViewMatrices matrices{
        .projection = view.projection,
        .view = view.view,
        .viewProjection = view.viewProjection,
        .invViewProjection = view.inverseViewProjection,
        .eyePos = view.eye,
        .projectionClipPlanes = {view.nearPlane, view.farPlane},
    };
    auto weather = frameInputs.weather;
    // Reuse the production packer's finite and bounded wind-vector admission.
    weather.windDir = math::vec3(deformation);
    weather.windSpeed = 1.0f;
    // Resolve observation once before packing. The same admitted strengths
    // control shader reads and graph demand, including a froxel-only request.
    const auto* fogPass = m_sources.scenePass ? m_sources.scenePass->volumetricFogPass() : nullptr;
    const auto fog = resolveFogObservation(m_policy.volumetricLighting,
        frameInputs.clusteredVolumetricFogEnabled, frameInputs.tuning.volumetricStrength,
        frameInputs.tuning.volumetricDistanceDensity,
        fogPass && fogPass->ready(fc.frameIndex, viewSlot),
        {frameInputs.tuning.volumetricNoiseAmplitude, frameInputs.tuning.volumetricPhaseG,
         frameInputs.tuning.volumetricInScatterStrength});
    const pbr::ViewPackerPolicy policy{
        .volumetricLighting = fog.effective != FogMode::Disabled,
        .volumetricClouds = m_policy.volumetricClouds,
        .shadowFilterMode = m_policy.shadowFilterMode,
    };
    const pbr::ViewPackerFrameInput input{
        .matrices = matrices,
        .lightSpaceMatrices = m_cachedCascadeMats,
        .shadowLightMatrices = shadowLightMatrices,
        .cascadeSplits = m_cachedSplits,
        .weather = weather,
        .firstDirToSun = frameInputs.firstDirToSun,
        .firstDirColor = frameInputs.firstDirColor,
        .secondDirToLight = frameInputs.secondDirToLight,
        .secondDirColor = frameInputs.secondDirColor,
        .hasSecondDir = frameInputs.hasSecondDir,
        .elapsedTime = deformation.w,
        .currentJitter = view.jitter,
        .prevJitter = historyValid ? committed.jitter : view.jitter,
        .prevViewProjection = historyValid ? committed.viewProjection : view.viewProjection,
        .volumetric = {
            .strength = fog.strength,
            .heightFalloff = frameInputs.tuning.volumetricHeightFalloff,
            .distanceDensity = frameInputs.tuning.volumetricDistanceDensity,
            .baseHeight = frameInputs.tuning.volumetricBaseHeight,
            .tint = frameInputs.tuning.volumetricTint,
            .noiseAmplitude = fog.scattering.noiseAmplitude,
            .inScatterStrength = fog.scattering.inScatterStrength,
            .phaseG = fog.scattering.phaseG,
        },
        .present = frameInputs.present,
        .gustStrength = gustStrength,
        .previousWindParams = historyValid ? committed.deformation : math::vec4(0.0f),
        .previousGustParams = math::vec4(historyValid ? committed.gustStrength : 0.0f, 0.0f, 0.0f, 0.0f),
    };
    pbr::ViewBlock vb = pbr::packViewUniformBlock(policy, input);
    if (viewSlot == 0 && family.count > 1U) {
        const FrameView& rightView = family.views[1];
        vb.rightViewProjection = pbr::safeMat4Or(rightView.viewProjection, vb.viewProjection);
        vb.rightInvViewProjection = pbr::safeMat4Or(
            rightView.inverseViewProjection,
            pbr::safeInverseMat4OrIdentity(vb.rightViewProjection));
        vb.rightEyePosWorld = math::vec4(
            pbr::finiteVec3Or(rightView.eye, math::vec3(vb.eyePosWorld)), 1.0f);
    }
    if (!historyValid) {
        vb.previousWindParams = vb.windParams;
        vb.previousGustParams = vb.gustParams;
    }
    if (slotIdx >= m_uploadedViewBlocks.size() ||
        slotIdx >= m_uploadedViewBlockValid.size() || !m_uploadedViewBlockValid[slotIdx] ||
        std::memcmp(&m_uploadedViewBlocks[slotIdx], &vb, sizeof(vb)) != 0) {
        std::memcpy(m_viewBuffers[slotIdx]->mapped(), &vb, sizeof(vb));
        if (slotIdx < m_uploadedViewBlocks.size() && slotIdx < m_uploadedViewBlockValid.size()) {
            m_uploadedViewBlocks[slotIdx] = vb;
            m_uploadedViewBlockValid[slotIdx] = true;
        }
    }
    auto& pending = m_pendingTemporal[slotIdx];
    pending.viewProjection = vb.viewProjection;
    pending.view = view.view;
    pending.projection = view.projection;
    pending.jitter = math::vec2(vb.jitterParams);
    pending.deformation = vb.windParams;
    pending.gustStrength = vb.gustParams.x;
    pending.viewEpoch = temporalViewEpoch;
    pending.meshGeneration = meshGeneration;
    pending.renderSequence = family.renderSequence;
    pending.targetGeneration = family.targetGeneration;
    pending.layout = family.layout;
    pending.viewCount = family.count;
    pending.valid = true;
    m_lastCamNear = view.nearPlane;
    m_lastCamFar = view.farPlane;

    ViewSnapshot snapshot{};
    snapshot.fog = fog;
    snapshot.postTime = observePostProcessWeatherTime(
        vb.weatherParams.y, vb.weatherParams.z, vb.weatherParams.w);
    snapshot.viewProjection = vb.viewProjection;
    snapshot.view = view.view;
    snapshot.projection = view.projection;
    snapshot.presentParams = vb.presentParams;
    snapshot.projectionClipPlanes = {view.nearPlane, view.farPlane};
    snapshot.eyePos = view.eye;
    snapshot.packedEyePosition = math::vec3(vb.eyePosWorld);
    snapshot.packedKeyDirection = math::vec3(vb.sunDirParam);
    snapshot.packedKeyRadiance = math::vec3(vb.sunColorScatter);
    snapshot.packedFill = math::vec2(vb.shadowAtlasParams.z, vb.shadowAtlasParams.w);
    snapshot.renderSequence = family.renderSequence;
    snapshot.temporalHistoryValid = historyValid;
    snapshot.frameView = view;
    return snapshot;
}

void ViewOrchestrator::settleTemporalFrame(
        std::uint32_t frameIndex, bool accepted) noexcept {
    if (frameIndex >= m_framesInFlight || m_pendingTemporal.empty()) return;

    bool anyPending = false;
    std::uint32_t committedViewCount = 0;
    for (std::uint32_t viewSlot = 0; viewSlot < kMaxPresentationViews; ++viewSlot) {
        TemporalViewState& pending = m_pendingTemporal[temporalKey(frameIndex, viewSlot)];
        if (pending.valid) {
            anyPending = true;
            if (accepted) {
                m_committedTemporal[viewSlot] = pending;
                committedViewCount = viewSlot + 1U;
            }
        } else if (accepted) {
            m_committedTemporal[viewSlot] = {};
        }
        pending = {};
    }

    if (accepted && anyPending) {
        m_committedViewCount = committedViewCount;
    }
}

} // namespace mgfx
