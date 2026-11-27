#pragma once

#include "mgfx/Drawable.h"
#include "mgfx/IndirectDrawRecordingPolicy.h"
#include "mgfx/MeshRecipeReport.h"
#include "mgfx/pbr/CameraSnapshot.h"
#include "vk/RenderGraph.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mgfx {
class MeshPass;
namespace vk { class Context; class Buffer; class Image; class DescriptorAllocator; }

// Frame-slot-owned reflected raster. A slot is resized only after its own
// fence, so another in-flight view keeps its current image and descriptor.
class PlanarReflectionPass {
public:
    PlanarReflectionPass(vk::Context& context, vk::DescriptorAllocator& descriptors,
                         VkDescriptorSetLayout viewLayout, VkDescriptorSetLayout materialLayout,
                         VkFormat colorFormat, VkFormat depthFormat, std::uint32_t frames,
                         bool vertexClipping = true, bool literalAuthoring = false,
                         IndirectDrawRecordingPolicy indirectDrawRecording = {},
                         bool terrainLayersEnabled = false, bool fullLighting = false,
                         bool compactInstancePipelines = true);
    ~PlanarReflectionPass();
    vk::ResourceID registerPass(vk::RenderGraph& graph, const std::string& prefix,
                                std::uint32_t frame, std::uint32_t view,
                                VkExtent2D sceneExtent, float linearScale, float plane,
                                VkDescriptorSet sourceSet, const pbr::ViewBlock& sourceView,
                                VkImageView stubView, VkSampler stubSampler,
                                const std::vector<Drawable::Item>& items,
                                MaterialLibrary* materials,
                                const std::array<vk::ResourceID, pbr::kNumShadowCascades>& cascades,
                                vk::ResourceID shadowAtlas, vk::ResourceID irradiance,
                                vk::ResourceID radiance, std::uint64_t budgetBytes);
    VkImageView imageView(std::uint32_t frame, std::uint32_t view) const;
    VkSampler sampler(std::uint32_t frame, std::uint32_t view) const;
    math::vec4 receiverParams(std::uint32_t frame, std::uint32_t view) const;
    VkFormat depthFormat() const { return m_depthFormat; }
    // Prepare without changing the active owner. Commit requires the caller to
    // have proved all submitted uses of every reflection slot have completed.
    bool prepareDepthFormat(VkFormat depthFormat);
    void commitPreparedDepthFormat() noexcept;
    void discardPreparedDepthFormat() noexcept;
    [[nodiscard]] std::uint64_t residentBytes() const noexcept;
    [[nodiscard]] bool solidVertexClipAvailable() const noexcept;
    [[nodiscard]] std::uint32_t clipFallbackRecipes() const noexcept;
    [[nodiscard]] MeshShaderArtifacts shaderArtifacts() const;
    MeshPass& meshPassForRecipePreparation() noexcept { return *m_mesh; }
private:
    struct Slot;
    Slot& slot(std::uint32_t frame, std::uint32_t view);
    vk::Context& m_context;
    vk::DescriptorAllocator& m_descriptors;
    VkDescriptorSetLayout m_viewLayout;
    VkFormat m_colorFormat;
    VkFormat m_depthFormat;
    VkFormat m_preparedDepthFormat = VK_FORMAT_UNDEFINED;
    std::uint32_t m_frames;
    std::vector<std::unique_ptr<Slot>> m_slots;
    std::unique_ptr<MeshPass> m_mesh;
};
} // namespace mgfx
