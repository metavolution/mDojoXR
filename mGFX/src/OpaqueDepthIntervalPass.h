#pragma once

#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/vk/Pipeline.h"

#include <cstdint>
#include <memory>
#include <vector>
#include <vulkan/vulkan.h>

namespace mgfx {
namespace vk { class Context; }

// The HDR generation owns the images. This pass owns only its pipeline and
// retired-slot descriptor caches, sealed before graph recording.
class OpaqueDepthIntervalPass {
public:
    struct Input {
        VkImage rasterImage = VK_NULL_HANDLE;
        VkImageView rasterView = VK_NULL_HANDLE;
        VkImage intervalImage = VK_NULL_HANDLE;
        VkImageView intervalView = VK_NULL_HANDLE;
        VkExtent2D extent{};
        std::uint64_t generation = 0;
    };

    OpaqueDepthIntervalPass(vk::Context& context, std::uint32_t framesInFlight);
    ~OpaqueDepthIntervalPass();
    OpaqueDepthIntervalPass(const OpaqueDepthIntervalPass&) = delete;
    OpaqueDepthIntervalPass& operator=(const OpaqueDepthIntervalPass&) = delete;

    // Cold snapshot of the completely constructed pipeline; synchronize queries
    // with the owner's lifetime.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;
    [[nodiscard]] bool hasCommittedShaderArtifacts() const noexcept {
        return shaderArtifacts_.pipelineCount != 0;
    }

    void beginFrame(std::uint32_t frameSlot);
    void validateDispatch(PresentationResourceKey key, const Input& input) const;
    void prepareDispatch(PresentationResourceKey key, const Input& input);
    void execute(VkCommandBuffer cmd, PresentationResourceKey key) const;

private:
    void cleanup() noexcept;
    struct Binding { Input input{}; bool prepared = false; };
    vk::Context* context_ = nullptr;
    std::uint32_t framesInFlight_ = 0;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::unique_ptr<vk::Pipeline> pipeline_;
    CommittedShaderArtifacts shaderArtifacts_;
    std::vector<VkDescriptorSet> sets_;
    std::vector<Binding> bindings_;
};
} // namespace mgfx
