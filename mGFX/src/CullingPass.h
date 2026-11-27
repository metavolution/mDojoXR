#pragma once

#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/math/Types.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/IRenderPass.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/FrameRenderTypes.h"
#include <array>
#include <vector>
#include <memory>
#include <string>

namespace mgfx {

struct CullingConfig {
    bool enabled = true;
};

class CullingPass : public IRenderPass {
public:
    CullingPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc);
    ~CullingPass() override;

    // IRenderPass interface
    void prepare() override;
    void execute(const vk::FrameContext& fc) override;
    void cleanup() override;
    void validate(std::vector<std::string>& failures) const override;

    // Committed native culling pipeline only; query at a synchronized boundary.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;

    // Each frame/view/mode owns a distinct set: two eyes may bind different
    // HZB images in the same command buffer. ScenePass supplies Engine's
    // configured frame-slot cardinality.
    void prepare(std::uint32_t framesInFlight);

    static constexpr std::uint32_t descriptorSetCountForFrames(
        std::uint32_t framesInFlight) noexcept {
        return framesInFlight * PresentationResourceKey::kMaxViews * kCullModes;
    }

    struct CullingDispatchContext {
        std::uint32_t drawCount = 0;
        std::uint32_t viewSlot = 0;
        VkBuffer boundsBuffer = VK_NULL_HANDLE;
        VkBuffer indirectBufferOut = VK_NULL_HANDLE;
        VkBuffer indirectBufferIn = VK_NULL_HANDLE;
        VkBuffer historyBuffer = VK_NULL_HANDLE;
        VkDeviceSize historyOffset = 0;
        VkDeviceSize historySize = VK_WHOLE_SIZE;
        VkImageView hzbView = VK_NULL_HANDLE;
        VkSampler hzbSampler = VK_NULL_HANDLE;
        math::mat4 view{1.0f};
        math::mat4 proj{1.0f};
        std::uint32_t outOffset = 0;
        std::uint32_t cullMode = 0; // 0=Frustum, 1=Early, 2=Late
        // Base element of this eye's visibility-history lane inside the
        // frame-slot history buffer. Keeping one buffer with explicit lanes
        // avoids descriptor-offset alignment constraints and prevents stereo
        // eyes from feeding current-frame visibility into one another.
        std::uint32_t historyBase = 0;
        float hzbWidth = 0.0f;
        float hzbHeight = 0.0f;
        std::array<math::vec4, 6> clipPlanes{};
        bool hasPrecomputedClipPlanes = false;
    };

    // Called only after FrameLoop retires this slot. Preparation seals bindings
    // until the next beginFrame; execute records commands without host writes.
    void beginFrame(std::uint32_t frameSlot);
    // Target publication invalidates handle caches even if Vulkan later
    // recycles the same numeric image-view/sampler handles for a new generation.
    void invalidateBindings() noexcept;
    // Check a lane's binding contract without changing its descriptors or seal.
    void validateDispatch(PresentationResourceKey key, const CullingDispatchContext& dispatchCtx) const;
    void prepareDispatch(PresentationResourceKey key, const CullingDispatchContext& dispatchCtx);
    void execute(VkCommandBuffer cmd, PresentationResourceKey key, const CullingDispatchContext& dispatchCtx);
    void execute(VkCommandBuffer cmd, std::uint32_t frameIndex, const CullingDispatchContext& dispatchCtx);
    void updateDescriptors(std::uint32_t frameIndex, const CullingDispatchContext& dispatchCtx);

    // Two-phase culling execution
    void recordPhase(VkCommandBuffer cmd, std::uint32_t frameIndex, OpaqueDrawPhase phase, const CullingDispatchContext& dispatchCtx);
    void recordPhase(VkCommandBuffer cmd, PresentationResourceKey key, OpaqueDrawPhase phase, const CullingDispatchContext& dispatchCtx);

private:
    // Mode separates indirect outputs; view separates HZB inputs. Neither may
    // rewrite a set used by another dispatch in the admitted frame.
    static constexpr std::uint32_t kCullModes = 3; // frustum / early / late
    std::size_t setIndex(PresentationResourceKey key, std::uint32_t cullMode) const;

    // Snapshot of what a set currently holds so identical re-writes can be
    // skipped — a redundant vkUpdateDescriptorSets still invalidates any
    // recording command buffer that already bound the set.
    struct SetContents {
        VkBuffer bounds = VK_NULL_HANDLE;
        VkBuffer out = VK_NULL_HANDLE;
        VkBuffer in = VK_NULL_HANDLE;
        VkBuffer history = VK_NULL_HANDLE;
        VkDeviceSize historyOffset = 0;
        VkDeviceSize historySize = VK_WHOLE_SIZE;
        VkImageView hzb = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        bool operator==(const SetContents&) const = default;
    };
    static SetContents contentsFor(const CullingDispatchContext& dispatchCtx);

    struct DescriptorState {
        SetContents contents{};
        bool prepared = false;
    };

    vk::Context* m_ctx;
    vk::DescriptorAllocator* m_descAlloc;
    CullingConfig m_cfg;
    std::uint32_t m_framesInFlight = 0;

    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    std::unique_ptr<vk::Pipeline> m_pipeline;
    std::string m_shaderPath; // published only after all prepare steps succeed

    std::vector<vk::OwnedDescriptorSet> m_descriptorSets;  // [frame/view key * modes + mode]
    std::vector<DescriptorState> m_descriptorStates;
};

} // namespace mgfx
