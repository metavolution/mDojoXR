#pragma once
#include <vulkan/vulkan.h>
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>
#include <array>
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/PresentationResourceKey.h"

namespace mgfx {
class PostProcessPipeline;
class HDRPass;
namespace vk { class DescriptorAllocator; }

class ProceduralWorldPass {
public:
    struct Config {
        std::uint32_t framesInFlight = 0;
        VkDescriptorSetLayout viewSetLayout = VK_NULL_HANDLE;
        VkFormat hdrFormat = VK_FORMAT_UNDEFINED;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
        // Legacy standalone G-buffer callers own normal and velocity together.
        // Engine supplies the immutable generation's actual attachment plan.
        bool velocityBufferRequired = true;
    };

    ProceduralWorldPass(vk::Context* ctx, Config config);
    ~ProceduralWorldPass();

    enum class MediaKind : std::uint8_t { Mist, Environment };
    // A borrowed descriptor and the exact frame/view target it samples. Its
    // image, view and sampler remain owned by the caller's target generation.
    struct PreparedMediaDepth {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        std::uint64_t targetGeneration = 0;
        std::uint32_t frameIndex = 0;
        std::uint32_t viewSlot = 0;
        VkExtent2D extent{};
        [[nodiscard]] bool valid() const noexcept {
            return set != VK_NULL_HANDLE && image != VK_NULL_HANDLE &&
                   view != VK_NULL_HANDLE && sampler != VK_NULL_HANDLE &&
                   targetGeneration != 0 && extent.width != 0 && extent.height != 0;
        }
    };
    struct PreparedMediaDraw {
        MediaKind kind = MediaKind::Environment;
        VkDescriptorSet viewSet = VK_NULL_HANDLE;
        VkDescriptorSet producerSet = VK_NULL_HANDLE;
        PreparedMediaDepth depth{};
        VkImageView hdrTarget = VK_NULL_HANDLE;
        VkExtent2D extent{};
        VkOffset2D offset{};
        [[nodiscard]] bool valid() const noexcept {
            return (kind == MediaKind::Mist || kind == MediaKind::Environment) &&
                   viewSet != VK_NULL_HANDLE && producerSet != VK_NULL_HANDLE &&
                   depth.valid() && hdrTarget != VK_NULL_HANDLE &&
                   extent.width == depth.extent.width && extent.height == depth.extent.height &&
                   offset.x == 0 && offset.y == 0;
        }
    };

    // Call after the graphics slot fence wait. ScenePass registers `image` as
    // the sampled depth resource and keeps both its generation and the field
    // producer alive until the submission has retired.
    [[nodiscard]] PreparedMediaDepth prepareMediaDepth(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        std::uint64_t targetGeneration, VkImage image, VkImageView view,
        VkSampler sampler, VkExtent2D extent);
    void executeMedia(VkCommandBuffer cmd, const PreparedMediaDraw& draw);

    // Owner-thread preparation during graph declaration. Geometry resources
    // are created transactionally only when a geometry payload is admitted.
    void prepareGeometry();
    struct PreparedGeometryDraw {
        PresentationResourceKey key{};
        std::uint64_t targetGeneration = 0;
        VkDescriptorSet viewSet = VK_NULL_HANDLE;
        VkDescriptorSet producerSet = VK_NULL_HANDLE;
        VkDescriptorSet temporalSet = VK_NULL_HANDLE;
        FrameImageTarget hdrTarget{}, depthTarget{}, normalTarget{}, velocityTarget{};
        FrameImageTarget previousHdr{};
        VkExtent2D extent{};
        VkOffset2D offset{};
        bool writeNormalGBuffer = false;
        bool writeVelocityBuffer = false;
        std::uint32_t pushConstantSize = 0;
        std::array<std::uint8_t, ProceduralPayload::kPushConstantCapacity> pushConstants{};
    };

    // The caller has retired this frame slot and is starting a new declaration.
    void beginGeometryFrame(std::uint32_t frameIndex);
    // Returned storage remains sealed through synchronous graph execution.
    [[nodiscard]] const PreparedGeometryDraw& prepareGeometryDraw(
        const vk::FrameContext& fc, const FrameViewContext& view,
        const FrameRenderPlan& plan, PostProcessPipeline& postPipeline,
        VkExtent2D extent, VkOffset2D offset);
    void execute(VkCommandBuffer cmd, const PreparedGeometryDraw& draw);

    static void computeRayEndpoints(
        const math::mat4& invViewProj,
        const math::vec2& ndc,
        math::vec3& outNearWorld,
        math::vec3& outFarWorld) noexcept;

    [[nodiscard]] static bool unprojectScreenRay(
        const math::mat4& view,
        const math::mat4& proj,
        const math::vec2& screenNdc,
        math::vec3& outRayOrigin,
        math::vec3& outRayDir) noexcept;

    // Procedural raster pipelines also bake the dynamic-rendering depth
    // attachment format. Stage the whole family before Engine publishes a
    // replacement presentation generation.
    bool prepareDepthFormat(VkFormat depthFormat);
    void commitPreparedDepthFormat() noexcept;
    void discardPreparedDepthFormat() noexcept;
    [[nodiscard]] VkFormat depthFormat() const noexcept { return m_depthFormat; }

    // HDR target replacement invalidates the temporal-history layout/content
    // assumption even when this pass's pipelines did not change. The next
    // execute() primes the new frame × view images before sampling history.
    void invalidateTemporalHistory() noexcept {
        m_temporalPrimed = false;
        m_temporalBarrierGeneration = 0;
        m_temporalBarrierOwner = nullptr;
        std::fill(m_boundTemporalViews.begin(), m_boundTemporalViews.end(), VK_NULL_HANDLE);
        std::fill(m_geometryDrawSealed.begin(), m_geometryDrawSealed.end(), false);
    }

private:
    struct PipelineGeneration {
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        std::vector<std::unique_ptr<vk::Pipeline>> pipelines;
        std::vector<std::unique_ptr<vk::Pipeline>> pipelinesGBuffer;
        std::unique_ptr<vk::Pipeline> mistPipeline;
        std::unique_ptr<vk::Pipeline> mistPipelineGBuffer;
    };

    [[nodiscard]] PipelineGeneration buildPipelineGeneration(
        VkFormat depthFormat, VkDescriptorSetLayout temporalSetLayout) const;
    void publishPipelineGeneration(PipelineGeneration&& generation) noexcept;
    void ensureMediaResources();

    vk::Context* m_ctx = nullptr;
    Config m_config{};
    // [EDUCATIONAL] Using vectors allows the pipeline to dynamically scale
    // the number of procedural environments (fractals, cellular automata, etc)
    // without hardcoding sizes, increasing modularity and extensibility.
    static constexpr std::uint32_t FRACTAL_VARIANT_COUNT = 4;
    std::vector<std::unique_ptr<vk::Pipeline>> m_pipelines;
    std::vector<std::unique_ptr<vk::Pipeline>> m_pipelinesGBuffer;
    // Participating mist contributes additively and reads, but never writes,
    // scene depth. Keeping this distinct protects opaque procedural worlds.
    std::unique_ptr<vk::Pipeline> m_mistPipeline;
    std::unique_ptr<vk::Pipeline> m_mistPipelineGBuffer;
    VkFormat m_depthFormat = VK_FORMAT_UNDEFINED;
    std::unique_ptr<PipelineGeneration> m_preparedDepthGeneration;
    std::optional<VkFormat> m_pendingDepthFormat;
    bool m_geometryReady = false;
    VkDescriptorSetLayout m_proceduralSetLayout = VK_NULL_HANDLE;

    // Color-only pipelines and depth descriptors are allocated only after a
    // media consumer is admitted; these pipelines do not bake depth format.
    VkDescriptorSetLayout m_mediaDepthLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_environmentSetLayout = VK_NULL_HANDLE;
    std::unique_ptr<vk::DescriptorAllocator> m_mediaDepthArena;
    std::vector<PreparedMediaDepth> m_mediaDepthBindings;
    std::unique_ptr<vk::Pipeline> m_mediaMistPipeline;
    std::unique_ptr<vk::Pipeline> m_mediaEnvironmentPipeline;
    
    VkDescriptorSetLayout m_temporalSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_temporalDescriptorPool = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_temporalDescriptorSets;
    std::vector<VkImageView> m_boundTemporalViews;
    std::vector<VkImageMemoryBarrier2> m_temporalPrimeBarriers;
    std::vector<PreparedGeometryDraw> m_geometryDraws;
    std::vector<bool> m_geometryDrawSealed;
    VkSampler m_temporalSampler = VK_NULL_HANDLE;
    bool m_temporalPrimed = false;
    std::uint64_t m_temporalBarrierGeneration = 0;
    const HDRPass* m_temporalBarrierOwner = nullptr;

    [[nodiscard]] std::size_t temporalIndex(
        std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        return PresentationResourceKey{frameIndex, viewSlot}.index(
            m_config.framesInFlight);
    }
};
}
