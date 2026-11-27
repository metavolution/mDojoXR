#pragma once

#include "mgfx/FrameRenderTypes.h"
#include "mgfx/SceneTargetLifecycle.h"
#include "mgfx/vk/Image.h"

#include <memory>
#include <vector>

namespace mgfx {

[[nodiscard]] constexpr bool isSupportedDirectDepthFormat(VkFormat format) noexcept {
    switch (format) {
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D16_UNORM:
        return true;
    default:
        return false;
    }
}

// App-owned attachments only. Native output images are borrowed after acquire;
// this owner neither creates nor releases an XR/WSI image. Engine will coordinate
// its transaction with matching pipeline owners before enabling the direct graph.
class DirectForwardTargets {
public:
    struct Config {
        VkExtent2D extent{0, 0};
        VkFormat colorFormat = VK_FORMAT_UNDEFINED;
        VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_2_BIT;
        bool preferTransient = true;
        bool subsampled = false;
        // Construction-owned capacity; dormant fixed-key slots own no attachments.
        std::uint32_t viewCapacity = PresentationResourceKey::kMaxViews;
        // 1 = per-eye 2D attachments, 2 = single-pass VK_KHR_multiview 2D_ARRAY attachments.
        std::uint32_t arrayLayers = 1;
    };

    struct AllocationStats {
        VkDeviceSize bytes = 0;
        VkDeviceSize lazyBytes = 0;
        std::size_t imageCount = 0;
        std::size_t transientImageCount = 0;
    };

    DirectForwardTargets(vk::Context& context, std::uint32_t framesInFlight);
    // As with commit, destruction requires retired GPU use. Engine owns that
    // outer lifetime boundary; this owner never waits in a destructor.
    ~DirectForwardTargets() = default;
    DirectForwardTargets(const DirectForwardTargets&) = delete;
    DirectForwardTargets& operator=(const DirectForwardTargets&) = delete;

    // Prepare owns at most one candidate alongside one live generation. No
    // allocation mutates live state; a failure destroys the complete candidate.
    bool prepareTargetsIfNeeded(const Config& config);
    void discardPreparedTargets() noexcept;
    // All fallible preparation across owners must finish first. The caller must
    // retire every GPU use of the old generation BEFORE this destructive commit.
    // This is a cold replacement boundary, not an implicit per-frame idle wait.
    void commitPreparedTargets() noexcept;

    // Only whole-output mono or independent XR eye images are admitted here.
    // SBS subrectangles need a deliberate shared-output rendering contract.
    // The coordinating Engine must match native output format/generation to
    // Config and supply a single-sample acquired output; borrowed handles alone
    // cannot prove those transport facts. No output survives this frame snapshot.
    [[nodiscard]] FrameSceneTargets sceneTargets(
        PresentationResourceKey key, const FrameViewContext& acquiredView) const;
    [[nodiscard]] AllocationStats allocationStats() const noexcept;
    [[nodiscard]] AllocationStats preparedAllocationStats() const noexcept;
    [[nodiscard]] bool matchesConfig(const Config& config) const noexcept;

    [[nodiscard]] static std::uint32_t findAttachmentMemoryTypeIndex(
        const VkPhysicalDeviceMemoryProperties& memoryProps,
        std::uint32_t memoryTypeBits,
        bool preferLazy) {
        return mgfx::findAttachmentMemoryTypeIndex(memoryProps, memoryTypeBits, preferLazy);
    }

private:
    struct Target {
        std::unique_ptr<vk::Image> color; // absent in direct1; native output is color
        std::unique_ptr<vk::Image> depth;
    };
    struct Generation {
        Config config;
        AllocationStats allocation;
        std::vector<Target> targets;
    };

    vk::Context& m_context;
    std::uint32_t m_framesInFlight;
    TargetGenerationSlot<Generation> m_generations;
};

} // namespace mgfx
