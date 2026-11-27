#pragma once

// SkyPass — analytic sky drawn INSIDE a scene render scope (no offscreen
// coverage alpha, no post-pass decision).
//
// One full-screen triangle pinned to the far plane (mobile/sky_quest.vert),
// depth-tested LESS with depth writes off, so it shades only pixels no opaque
// geometry covered. Record it after the opaque draws of the same scope.
// Used by the direct-forward presentation path (no composition pass) and by
// B10G11R11 HDR targets (no alpha channel to carry coverage).
//
// Construction-owned: colour format, depth format and sample count must match
// the scope it is recorded into. Descriptor interface = the scene view set
// (set 0) shared with MeshPass; no push constants, no resources of its own.
//
// docu/PLAN-QUEST3-ROOM01-NATIVE-72HZ-DIRECT-FORWARD-RENDER-CORE-2026-10-21.md S3

#include <cstdint>
#include <memory>
#include <optional>

#include <vulkan/vulkan.h>

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/pbr/Tonemap.h"
#include "mgfx/CommittedShaderArtifacts.h"

namespace mgfx {

struct SkyPassConfig {
    VkFormat              colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat              depthFormat = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
    VkDescriptorSetLayout viewSetLayout = VK_NULL_HANDLE;
    // Optional shared VkPipelineLayout (e.g., MeshPass::sharedPipelineLayout()).
    // When supplied, SkyPass shares the exact set-0/set-1/push-constant layout
    // contract with MeshPass so binding SkyPass inside a direct-forward eye scope
    // preserves set 1 (materialSet) and push constants across Opaque -> Sky -> Translucent.
    VkPipelineLayout      sharedLayout = VK_NULL_HANDLE;
    // Display-linear tonemapped output into an sRGB attachment. The base
    // variant retains scene-linear radiance for HDR scene scopes.
    bool directOutput = false;
    // Same cold choice as MeshPass; absent for standalone runtime selection.
    std::optional<pbr::TonemapCurve> directTonemapCurve = std::nullopt;
    bool fragmentDensityMap = false;
    std::uint32_t viewMask = 0;
};

class SkyPass {
public:
    SkyPass(vk::Context* ctx, const SkyPassConfig& cfg);

    // Records into an already-begun rendering scope, binds set 0 and draws.
    // By default sets the given viewport/scissor rectangle. Passing false
    // requires the scope owner to have established that exact dynamic state.
    // When `boundViewSet` is non-null, skips `vkCmdBindDescriptorSets` if
    // `*boundViewSet == viewSet` and updates `*boundViewSet = viewSet` on bind.
    void record(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                VkExtent2D extent, VkOffset2D offset = {0, 0},
                bool setViewport = true,
                VkDescriptorSet* boundViewSet = nullptr) const;

    [[nodiscard]] const SkyPassConfig& config() const noexcept { return m_cfg; }
    // Requirements of this successfully constructed pipeline only.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;
    [[nodiscard]] VkPipelineLayout layout() const noexcept {
        return m_pipeline ? m_pipeline->layout() : VK_NULL_HANDLE;
    }

private:
    SkyPassConfig m_cfg;
    std::unique_ptr<vk::Pipeline> m_pipeline;
    CommittedShaderArtifacts m_shaderArtifacts;
};

}  // namespace mgfx
