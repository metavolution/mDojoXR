#pragma once

#include "mgfx/IRenderPass.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/SceneTargetShape.h"

#include <vector>
#include <memory>
#include <array>

namespace mgfx {

struct BloomPassConfig {
    bool enabled = true;
    float threshold = 1.0f;
    float intensity = 1.0f;
    float strength = 0.05f;
    std::uint32_t mipCount = 5;
    VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    std::uint32_t framesInFlight = 2;
};

class BloomPass : public IRenderPass {
public:
    friend class PostProcessPipeline;
    BloomPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, const BloomPassConfig& cfg);
    ~BloomPass() override;

    void prepare() override;
    void cleanup() override;
    void execute(const vk::FrameContext& fc) override;
    void validate(std::vector<std::string>& failures) const override;

    // Stable pipeline/source-resource commitment only, not target or render
    // readiness. Query at an externally synchronized boundary.
    [[nodiscard]] bool hasCommittedShaderArtifacts() const noexcept {
        return m_shaderArtifacts.pipelineCount != 0;
    }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;

    // Post sets are borrowed: descriptor writes update their bindings but do
    // not transfer ownership or replace the handles in the collection.
    void initialize(VkExtent2D hdrExtent, const std::vector<VkImageView>& sourceViews,
                    const std::vector<VkDescriptorSet>& postSets);
    void initialize(const SceneTargetShape& targetShape,
                    const std::vector<VkImageView>& hdrViews,
                    const std::vector<VkDescriptorSet>& postSets);
    void initialize(const SceneTargetShape& targetShape, VkImageView defaultHdrView);
    void resize(const SceneTargetShape& targetShape, VkImageView defaultHdrView);
    void destroy();

    // Stable-capacity preparation: pipelines and descriptor sets may be
    // allocated here without changing the live extent-owned target generation.
    void ensureRuntimeResources(const std::vector<VkImageView>& sourceViews,
                                VkExtent2D sourceExtent);
    void ensureRuntimeResources(const std::vector<VkImageView>& hdrViews);

    // Transactional extent-owned target refresh. Image/view generations stay
    // private until the coordinator commits all post-process owners together.
    bool prepareTargetsIfNeeded(VkExtent2D hdrExtent);
    bool prepareTargetsIfNeeded(const SceneTargetShape& targetShape);
    void commitPreparedTargets() noexcept;
    void discardPreparedTargets() noexcept;

    // Compatibility wrapper for callers that own only BloomPass.
    void recreateTargetsIfNeeded(VkExtent2D hdrExtent,
                                 const std::vector<VkDescriptorSet>& postSets);
    void recreateTargetsIfNeeded(const SceneTargetShape& targetShape,
                                 const std::vector<VkDescriptorSet>& postSets);

    struct Output {
        VkImage image = VK_NULL_HANDLE;
        VkImageView fullView = VK_NULL_HANDLE;
        VkExtent2D extent{0, 0};
        std::uint32_t mipCount = 0;
    };
    // Validate publication before graph sealing. Output borrows the current
    // generation; its image and fullView are the same chain post binding 1 uses.
    [[nodiscard]] Output prepareView(std::uint32_t frameIndex, std::uint32_t viewSlot,
                                     VkImageView sourceView, VkExtent2D sourceExtent) const;
    // Graph owns the whole-image COLOR_ATTACHMENT entry. Local mip transitions
    // leave every level SHADER_READ_ONLY; sampling uses the prepared descriptor.
    void render(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot);
    void render(VkCommandBuffer cmd, std::uint32_t frameIndex,
                std::uint32_t viewSlot, VkImageView sourceView);

    void refreshRuntimeState(const std::vector<VkImageView>& sourceViews,
                             VkExtent2D sourceExtent);
    void refreshRuntimeState(const std::vector<VkImageView>& hdrViews,
                             const SceneTargetShape& targetShape);
    void refreshRuntimeState();

    void setConfig(const BloomPassConfig& cfg) { m_cfg = cfg; }
    void setMipCount(std::uint32_t n);
    const BloomPassConfig& config() const { return m_cfg; }

    // Used when disabled to stub the post.frag binding 1.
    void stubPostDescriptor(const std::vector<VkDescriptorSet>& postSets,
                            VkDescriptorImageInfo stubInfo);

    VkSampler sampler() const { return m_sampler; }
    [[nodiscard]] VkPipelineLayout pipelineLayout() const noexcept { return m_pipelineLayout; }
    [[nodiscard]] const SceneTargetShape& targetShape() const noexcept { return m_targetShape; }
    [[nodiscard]] VkFormat resolveBloomFormat() const noexcept;
    void bindSourceDescriptor(std::size_t resourceIndex, VkImageView sourceView);

private:
    struct BloomMip {
        VkImageView view = VK_NULL_HANDLE;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        // Descriptor-set capacity is stable engine-lifetime state. It is not
        // part of the extent-owned image generation and is rewritten only
        // after a generation commits.
        VkDescriptorSet sampleSet = VK_NULL_HANDLE;
        VkImageView boundSampleView = VK_NULL_HANDLE;
        VkSampler boundSampleSampler = VK_NULL_HANDLE;
    };
    struct BloomTarget {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView fullView = VK_NULL_HANDLE;
        std::uint32_t mipCount = 0;
        VkDescriptorSet boundPostSet = VK_NULL_HANDLE;
        VkImageView boundPostFullView = VK_NULL_HANDLE;
        VkSampler boundPostSampler = VK_NULL_HANDLE;
        std::array<BloomMip, pbr::kMaxBloomMips> mips{};
    };
    struct TargetGeneration {
        std::vector<BloomTarget> targets;
        SceneTargetShape targetShape{};
        VkExtent2D baseExtent{0, 0};
        std::uint32_t mipCountAlloc = 0;
    };

    void destroyTargetImages(BloomTarget& target) noexcept;
    void destroyGeneration(TargetGeneration& generation) noexcept;
    void ensureTargetDescriptorCapacity(std::uint32_t mipCountReq);
    void publishSourceDescriptors(const std::vector<VkImageView>& sourceViews,
                                  VkExtent2D sourceExtent, bool force = false) noexcept;
    void validateTargetPublication(const std::vector<VkDescriptorSet>& postSets) const;
    void publishTargetDescriptors(const std::vector<VkDescriptorSet>& postSets) noexcept;

    vk::Context* m_ctx = nullptr;
    vk::DescriptorAllocator* m_descAlloc = nullptr;
    BloomPassConfig m_cfg;
    VkFormat m_bloomFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

    std::vector<BloomTarget> m_targets;
    SceneTargetShape m_targetShape{};
    VkExtent2D m_baseExtent = {0, 0};
    std::uint32_t m_mipCountAlloc = 0;
    std::unique_ptr<TargetGeneration> m_preparedTargets;

    VkSampler m_sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_sourceSets;
    // Sampler/layout are generation-stable; retain views to prove graph input
    // identity and avoid rewriting unchanged live bindings during preparation.
    std::vector<VkImageView> m_sourceViews;
    VkExtent2D m_sourceExtent{0, 0};
    std::unique_ptr<vk::Pipeline> m_combinePipeline;
    std::unique_ptr<vk::Pipeline> m_additivePipeline;
    CommittedShaderArtifacts m_shaderArtifacts;

    [[nodiscard]] std::size_t resourceIndex(std::uint32_t frameIndex,
                                            std::uint32_t viewSlot) const {
        return PresentationResourceKey{frameIndex, viewSlot}.index(m_cfg.framesInFlight);
    }
    [[nodiscard]] std::size_t resourceCount() const {
        return static_cast<std::size_t>(m_cfg.framesInFlight) *
               PresentationResourceKey::kMaxViews;
    }
};

} // namespace mgfx
