#include "PlanarReflectionPass.h"
#include "MeshPass.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/WaterReceiverSurface.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Image.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <limits>

namespace mgfx {
struct PlanarReflectionPass::Slot {
    std::unique_ptr<vk::Image> color, depth;
    std::unique_ptr<vk::Buffer> view, params;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkExtent2D extent{};
    float plane = 0.0f;
};

PlanarReflectionPass::PlanarReflectionPass(vk::Context& context,
        vk::DescriptorAllocator& descriptors, VkDescriptorSetLayout viewLayout,
        VkDescriptorSetLayout materialLayout, VkFormat colorFormat, VkFormat depthFormat,
        std::uint32_t frames, bool vertexClipping, bool literalAuthoring,
        IndirectDrawRecordingPolicy indirectDrawRecording, bool terrainLayersEnabled,
        bool fullLighting, bool compactInstancePipelines)
    : m_context(context), m_descriptors(descriptors), m_viewLayout(viewLayout),
      m_colorFormat(colorFormat), m_depthFormat(depthFormat), m_frames(frames),
      m_slots(frames * PresentationResourceKey::kMaxViews) {
    MeshPassConfig config{};
    config.hdrFormat = colorFormat;
    config.depthFormat = depthFormat;
    config.viewSetLayout = viewLayout;
    config.materialSetLayout = materialLayout;
    config.translucentEnabled = false;
    config.writeNormalGBufferConstraint = false;
    config.clusteredStudioPbr = true;
    config.fullDirectLighting = fullLighting;
    config.planarReflectionOnly = true;
    config.reflectionVertexClipEnabled = vertexClipping && context.device().supportsShaderClipDistance();
    config.allowLiteralReload = literalAuthoring;
    config.indirectDrawRecording = indirectDrawRecording;
    config.terrainLayersEnabled = terrainLayersEnabled;
    config.compactInstancePipelines = compactInstancePipelines;
    m_mesh = std::make_unique<MeshPass>(&context, config);
}
PlanarReflectionPass::~PlanarReflectionPass() {
    // Slots borrow the Engine's long-lived pool, so return their sets when
    // this owner is retired. The caller drains accepted GPU use first.
    for (const auto& slot : m_slots)
        if (slot && slot->set != VK_NULL_HANDLE) m_descriptors.free(slot->set);
}
bool PlanarReflectionPass::prepareDepthFormat(VkFormat depthFormat) {
    discardPreparedDepthFormat();
    if (depthFormat == VK_FORMAT_UNDEFINED)
        throw std::invalid_argument("reflection depth format is undefined");
    if (depthFormat == m_depthFormat) return false;
    if (!m_mesh->preparePipelineFormats(m_colorFormat, depthFormat))
        throw std::logic_error("reflection mesh depth format disagrees with its owner");
    m_preparedDepthFormat = depthFormat;
    return true;
}

void PlanarReflectionPass::commitPreparedDepthFormat() noexcept {
    if (m_preparedDepthFormat == VK_FORMAT_UNDEFINED) return;
    m_mesh->commitPreparedPipelineFormats();
    for (auto& slot : m_slots) {
        if (slot && slot->set != VK_NULL_HANDLE) m_descriptors.free(slot->set);
        slot.reset();
    }
    m_depthFormat = m_preparedDepthFormat;
    m_preparedDepthFormat = VK_FORMAT_UNDEFINED;
}

void PlanarReflectionPass::discardPreparedDepthFormat() noexcept {
    m_mesh->discardPreparedPipelineFormats();
    m_preparedDepthFormat = VK_FORMAT_UNDEFINED;
}

bool PlanarReflectionPass::solidVertexClipAvailable() const noexcept {
    return m_mesh->reflectionSolidVertexClipAvailable();
}
std::uint32_t PlanarReflectionPass::clipFallbackRecipes() const noexcept {
    return m_mesh->reflectionClipFallbackRecipes();
}
MeshShaderArtifacts PlanarReflectionPass::shaderArtifacts() const {
    return m_mesh->shaderArtifacts();
}
std::uint64_t PlanarReflectionPass::residentBytes() const noexcept {
    std::uint64_t total = 0;
    for (const auto& slot : m_slots) if (slot) {
        if (slot->color) total += slot->color->allocationSize();
        if (slot->depth) total += slot->depth->allocationSize();
    }
    return total;
}

// Ask the Vulkan driver for the actual allocation requirements before either
// device-memory allocation. This exactly mirrors Image's non-exported 2D,
// single-level optimal-tiling creation contract.
static bool reflectionImageBytes(VkDevice device, VkExtent2D extent, VkFormat format,
                                 VkImageUsageFlags usage, VkDeviceSize& bytes) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D; info.format = format;
    info.extent = {extent.width, extent.height, 1};
    info.mipLevels = 1; info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE; info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage image = VK_NULL_HANDLE;
    const VkResult result = vkCreateImage(device, &info, nullptr, &image);
    if (result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_SURFACE_LOST_KHR)
        throw vk::VulkanError("PlanarReflectionPass: image preflight failed", result);
    if (result != VK_SUCCESS) return false;
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device, image, &requirements);
    vkDestroyImage(device, image, nullptr);
    bytes = requirements.size;
    return bytes != 0;
}
PlanarReflectionPass::Slot& PlanarReflectionPass::slot(std::uint32_t frame, std::uint32_t view) {
    const auto i = PresentationResourceKey{frame, view}.index(m_frames);
    if (!m_slots.at(i)) {
        auto s = std::make_unique<Slot>();
        s->view = std::make_unique<vk::Buffer>(m_context, sizeof(pbr::ViewBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
        s->params = std::make_unique<vk::Buffer>(m_context, sizeof(pbr::WaterViewParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
        const pbr::WaterReceiverParams zero{math::vec4(0.f), math::uvec4(0u),
                                            math::uvec4(0u), math::vec4(0.f)};
        const pbr::WaterViewParams disabled{math::vec4(0.f), {zero, zero}};
        s->params->write(&disabled, sizeof(disabled));
        s->set = m_descriptors.allocate(m_viewLayout);
        m_slots[i] = std::move(s);
    }
    return *m_slots[i];
}

vk::ResourceID PlanarReflectionPass::registerPass(vk::RenderGraph& graph,
        const std::string& prefix, std::uint32_t frame, std::uint32_t view,
        VkExtent2D sceneExtent, float linearScale, float plane, VkDescriptorSet sourceSet,
        const pbr::ViewBlock& sourceView, VkImageView stubView, VkSampler stubSampler,
        const std::vector<Drawable::Item>& items, MaterialLibrary* materials,
        const std::array<vk::ResourceID, pbr::kNumShadowCascades>& cascades,
        vk::ResourceID shadowAtlas, vk::ResourceID irradiance,
        vk::ResourceID radiance, std::uint64_t budgetBytes) {
    if (!sceneExtent.width || !sceneExtent.height || !std::isfinite(plane) || !std::isfinite(linearScale) || linearScale <= 0.f)
        throw std::invalid_argument("invalid planar reflection view");
    Slot& s = slot(frame, view);
    s.plane = plane;
    // This slot was admitted only after its fence. Replace just its images,
    // retaining all other in-flight slots on their original extent.
    const float limit = static_cast<float>(m_context.device().properties().limits.maxImageDimension2D);
    const float scale = std::min({linearScale, 1.0f, limit / sceneExtent.width, limit / sceneExtent.height});
    const VkExtent2D extent{
        std::max(1u, static_cast<unsigned>(std::lround(sceneExtent.width * scale))),
        std::max(1u, static_cast<unsigned>(std::lround(sceneExtent.height * scale)))};
    if (!s.color || s.extent.width != extent.width || s.extent.height != extent.height) {
        const std::uint64_t resident = residentBytes();
        VkDeviceSize colorBytes = 0, depthBytes = 0;
        const auto device = m_context.device().logical();
        if (!reflectionImageBytes(device, extent, m_colorFormat,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, colorBytes) ||
            !reflectionImageBytes(device, extent, m_depthFormat,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, depthBytes) ||
            resident > budgetBytes || colorBytes > budgetBytes - resident ||
            depthBytes > budgetBytes - resident - colorBytes)
            return vk::kInvalidResourceID;
        vk::Image::CreateInfo color{};
        color.width = extent.width; color.height = extent.height;
        color.format = m_colorFormat;
        color.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        color.addressU = color.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        try {
            auto newColor = std::make_unique<vk::Image>(m_context, color);
            // Keep the simultaneous old and new images inside the admitted peak.
            if (newColor->allocationSize() > budgetBytes - resident ||
                depthBytes > budgetBytes - resident - newColor->allocationSize())
                return vk::kInvalidResourceID;
            vk::Image::CreateInfo depth{};
            depth.width = extent.width; depth.height = extent.height;
            depth.format = m_depthFormat;
            depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            depth.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            auto newDepth = std::make_unique<vk::Image>(m_context, depth);
            if (newDepth->allocationSize() > budgetBytes - resident - newColor->allocationSize())
                return vk::kInvalidResourceID;
            s.color = std::move(newColor);
            s.depth = std::move(newDepth);
            s.extent = extent;
        } catch (const vk::VulkanError& error) {
            // Device and surface loss must reach the frame recovery owner.
            if (error.result() == VK_ERROR_DEVICE_LOST ||
                error.result() == VK_ERROR_SURFACE_LOST_KHR) throw;
            return vk::kInvalidResourceID;
        } catch (const std::exception&) {
            // This optional pass degrades to the existing environment reflection.
            return vk::kInvalidResourceID;
        }
    }
    math::mat4 mirror(1.0f);
    mirror[1][1] = -1.0f;
    mirror[3][1] = 2.0f * plane;
    pbr::ViewBlock reflected = sourceView;
    reflected.viewProjection = sourceView.viewProjection * mirror;
    reflected.invViewProjection = mirror * sourceView.invViewProjection;
    reflected.prevViewProjection = reflected.viewProjection;
    reflected.eyePosWorld.y = 2.0f * plane - sourceView.eyePosWorld.y;
    s.view->write(&reflected, sizeof(reflected));
    unsigned cascadeMask = 0;
    for (unsigned c = 0; c < cascades.size(); ++c)
        if (cascades[c] != vk::kInvalidResourceID) cascadeMask |= 1u << c;
    const math::vec4 clip(plane, 1.0f, static_cast<float>(cascadeMask),
                          shadowAtlas != vk::kInvalidResourceID ? 1.0f : 0.0f);
    s.params->write(&clip, sizeof(clip));

    // Every source binding is current for this frame slot. Binding 11 is not
    // part of the mesh view layout; override view and reflection descriptors.
    std::vector<VkCopyDescriptorSet> copies;
    for (std::uint32_t b = 0; b <= pbr::kWaterReceiverIndicesBinding; ++b) {
        if (b == 11 || b == pbr::kViewBinding || b == pbr::kPlanarReflectionMapBinding ||
            b == pbr::kPlanarReflectionParamsBinding) continue;
        VkCopyDescriptorSet copy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
        copy.srcSet = sourceSet; copy.srcBinding = b;
        copy.dstSet = s.set; copy.dstBinding = b;
        copy.descriptorCount = b == pbr::kShadowMapBinding ? pbr::kNumShadowCascades :
            (b == pbr::kWaterReceiverVerticesBinding || b == pbr::kWaterReceiverIndicesBinding
                 ? kMaxWaterReceiverSurfaces : 1);
        copies.push_back(copy);
    }
    auto device = m_context.device().logical();
    vkUpdateDescriptorSets(device, 0, nullptr, static_cast<std::uint32_t>(copies.size()), copies.data());
    VkDescriptorBufferInfo viewInfo{s.view->handle(), 0, sizeof(pbr::ViewBlock)};
    VkDescriptorBufferInfo paramInfo{s.params->handle(), 0, sizeof(pbr::WaterViewParams)};
    VkDescriptorImageInfo stub{stubSampler, stubView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet writes[3]{};
    for (auto& w : writes) { w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w.dstSet = s.set; w.descriptorCount = 1; }
    writes[0].dstBinding = pbr::kViewBinding; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[0].pBufferInfo = &viewInfo;
    writes[1].dstBinding = pbr::kPlanarReflectionMapBinding; writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[1].pImageInfo = &stub;
    writes[2].dstBinding = pbr::kPlanarReflectionParamsBinding; writes[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[2].pBufferInfo = &paramInfo;
    vkUpdateDescriptorSets(device, 3, writes, 0, nullptr);

    const auto color = graph.registerImage(prefix + "PlanarColor", s.color->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
        {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT});
    const auto depth = graph.registerImage(prefix + "PlanarDepth", s.depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT,
        {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_DEPTH_BIT});
    auto pass = graph.addPass(prefix + "PlanarReflection");
    for (auto resource : cascades) {
        if (resource != vk::kInvalidResourceID)
            pass.read(resource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                      VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    if (shadowAtlas != vk::kInvalidResourceID)
        pass.read(shadowAtlas, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                  VK_IMAGE_ASPECT_DEPTH_BIT);
    for (auto environment : {irradiance, radiance})
        if (environment != vk::kInvalidResourceID)
            pass.read(environment, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
    pass.write(color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
               VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT)
        .write(depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
               VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
               VK_IMAGE_ASPECT_DEPTH_BIT)
        .execute([this, &s, &items, materials, cascadeMask, shadowAtlas](VkCommandBuffer cmd) {
            VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            ca.imageView = s.color->view(); ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            ca.clearValue.color = {{0.f, 0.f, 0.f, 0.f}};
            VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            da.imageView = s.depth->view(); da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            da.clearValue.depthStencil = {1.f, 0};
            VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
            info.renderArea.extent = s.extent; info.layerCount = 1;
            info.colorAttachmentCount = 1; info.pColorAttachments = &ca; info.pDepthAttachment = &da;
            vkCmdBeginRendering(cmd, &info);
            m_mesh->playbackPlanarReflection(cmd, s.set, items, s.extent, materials, cascadeMask != 0 || shadowAtlas != vk::kInvalidResourceID);
            vkCmdEndRendering(cmd);
        }).build();
    return color;
}
VkImageView PlanarReflectionPass::imageView(std::uint32_t frame, std::uint32_t view) const {
    return m_slots.at(PresentationResourceKey{frame, view}.index(m_frames))->color->view();
}
VkSampler PlanarReflectionPass::sampler(std::uint32_t frame, std::uint32_t view) const {
    return m_slots.at(PresentationResourceKey{frame, view}.index(m_frames))->color->sampler();
}
math::vec4 PlanarReflectionPass::receiverParams(std::uint32_t frame, std::uint32_t view) const {
    const auto& s = *m_slots.at(PresentationResourceKey{frame, view}.index(m_frames));
    return {s.plane, 0.f, 1.f, 1.f};
}
} // namespace mgfx
