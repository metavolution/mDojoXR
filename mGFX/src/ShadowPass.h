#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/math/Types.h"
#include "mgfx/Drawable.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/FrameViews.h"
#include "mgfx/ShadowAtlasAdmission.h"
#include "mgfx/ShadowPassConfig.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "vk/RenderGraph.h"

#include <vector>
#include <span>
#include <memory>
#include <array>
#include <limits>
#include <optional>

namespace mgfx {

class MeshPass;
class MaterialLibrary;

class ShadowPass {
public:
    static constexpr std::uint32_t kNoFrameSlot = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::uint32_t kAllCascadesMask = (1U << pbr::kNumShadowCascades) - 1U;

    ShadowPass(vk::Context* ctx, const ShadowPassConfig& cfg);
    ~ShadowPass();

    void initialize(VkDescriptorSetLayout viewSetLayout, VkDescriptorSetLayout materialSetLayout);
    void destroy();

    void resetPerFrame(std::uint32_t frameIndex) noexcept;
    void settleTemporalFrame(std::uint32_t frameIndex, bool accepted) noexcept;

    math::vec3 computeCascadeSplits(float near, float far, float lambda = 0.5f) const;

    std::array<math::mat4, pbr::kNumShadowCascades> computeCascadeLightSpaceMatrices(
        const pbr::LightsBlock* lb,
        const Camera& cam,
        float aspect) const;

    using CascadeFrame = FrameShadowCascades;
    // Value-only preparation from the actual family. Shared receivers are fit
    // before draw collection. A valid frame slot stages metadata for
    // `settleTemporalFrame()`. Distant interleaving is currently ignored: all
    // cascades refresh until caster identity and held-image graph ownership
    // have a complete contract.
    // Empty/invalid inputs return no candidate, never identity shadow matrices.
    [[nodiscard]] std::optional<CascadeFrame> prepareCascadeFrame(
        const pbr::LightsBlock* lb,
        const FrameViews& family,
        std::uint32_t frameIndex = kNoFrameSlot) const;

    void assignShadowAtlasTiles(
        const pbr::LightSourceRegistry& reg,
        std::uint32_t lightSpan,
        pbr::GPULightBlock* ioPackedLights);

    // A nonzero token is caller-owned and identifies an unchanged registry.
    // Zero preserves unconditional refresh for direct callers.
    void assignShadowAtlasTiles(
        const pbr::LightSourceRegistry& reg,
        std::uint64_t lightsGeneration = 0);

    void invalidateShadowAtlasAdmission() noexcept { m_shadowAtlasAdmissionDirty = true; }
    const ShadowAtlasAdmission& shadowAtlasAdmission() const noexcept { return m_shadowAtlasAdmission; }

    // Immutable frame binding: shadows choose raster/pipeline state, while
    // MeshPass owns indexed mesh playback. Copying this binding only borrows
    // generation owners and the Engine-frozen item stream; it owns no callable.
    struct DrawBucketSource {
        MeshPass* meshPass = nullptr;
        MaterialLibrary* materials = nullptr;
        std::span<const Drawable::Item> items;
    };

    void registerResources(vk::RenderGraph& graph, std::uint32_t frameIndex);

    // rasterEnabled is the effective frame admission, including pipeline
    // readiness/demand. False still prepares sampled-readable owned images.
    void registerPasses(vk::RenderGraph& graph,
                      const vk::FrameContext& fc,
                      VkDescriptorSet viewSet,
                      const FrameDrawIndex& drawIndex,
                      bool rasterEnabled,
                      DrawBucketSource drawSource);

    void validate(std::vector<std::string>& failures) const;

    [[nodiscard]] bool pipelinesAvailable() const noexcept;
    [[nodiscard]] bool rigid32ShadowPipelinesAvailable() const noexcept;
    [[nodiscard]] bool affine64ShadowPipelinesAvailable() const noexcept;
    // Cold snapshot after complete initialization; requires external synchronization.
    [[nodiscard]] bool shaderArtifactsReady() const noexcept { return m_shaderArtifactsReady; }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const {
        return m_shaderArtifacts;
    }

    VkSampler sampler() const { return m_sampler; }
    VkImageView depthStubView() const {
        return m_depthStub ? m_depthStub->view() : VK_NULL_HANDLE;
    }
    VkImageView cascadeView(std::uint32_t frameIdx, std::uint32_t cascadeIdx) const {
        if (m_targets.empty()) return depthStubView();
        const VkImageView view = m_targets[frameIdx].cascades[cascadeIdx].view;
        if (view != VK_NULL_HANDLE) return view;
        const VkImageView primary = m_targets[frameIdx].cascades[0].view;
        return primary != VK_NULL_HANDLE ? primary : depthStubView();
    }
    VkImageView atlasView(std::uint32_t frameIdx) const {
        if (m_atlases.empty()) return depthStubView();
        const VkImageView view = m_atlases[frameIdx].view;
        return view != VK_NULL_HANDLE ? view : depthStubView();
    }
    vk::Image* atlasStub() const { return m_atlasStub.get(); }
    vk::Image* depthStub() const { return m_depthStub.get(); }

    const std::array<math::mat4, pbr::kMaxShadowedLights>& shadowedLightMatrices() const {
        return m_shadowedLightMatrices;
    }
    std::uint32_t shadowedLightCount() const { return m_shadowedLightCount; }
    const math::vec3& cascadeSplits() const { return m_cascadeSplits; }

    void setConfig(const ShadowPassConfig& cfg) { m_cfg = cfg; invalidateShadowAtlasAdmission(); }
    const ShadowPassConfig& config() const { return m_cfg; }

    const std::string& cascadeName(std::uint32_t c) const { return m_cascadeNames[c]; }
    const std::string& passCascadeName(std::uint32_t c) const { return m_passCascadeNames[c]; }
    const std::string& atlasName() const { return m_atlasName; }
    vk::ResourceID cascadeResourceId(std::uint32_t c) const noexcept {
        return c < m_cascadeResourceIds.size() ? m_cascadeResourceIds[c] : vk::kInvalidResourceID;
    }
    vk::ResourceID atlasResourceId() const noexcept { return m_atlasResourceId; }
    const std::string& passAtlasName() const { return m_passAtlasName; }

    [[nodiscard]] VkPipelineLayout opaquePipelineLayout() const noexcept {
        return m_opaquePipelineLayout;
    }
    [[nodiscard]] VkPipelineLayout maskedPipelineLayout() const noexcept {
        return m_maskedPipelineLayout;
    }

private:
    struct ShadowCascade {
        VkImage        image  = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView    view   = VK_NULL_HANDLE;
    };
    struct ShadowTarget {
        std::array<ShadowCascade, pbr::kNumShadowCascades> cascades{};
    };
    struct ShadowAtlas {
        VkImage        image  = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView    view   = VK_NULL_HANDLE;
    };

    struct ShadowPipelineChoice {
        const vk::Pipeline* pipeline = nullptr;
        bool                bindMaterial = false;
    };

    ShadowPipelineChoice shadowPipelineFor(
        bool doubleSided, bool alphaTested, bool compact = false,
        bool rigid32 = false, bool affine64 = false) const;

    void playbackShadowPass(VkCommandBuffer cmd,
                            VkDescriptorSet viewSet,
                            const FrameDrawIndex& drawIndex,
                            std::uint32_t matrixIdx,
                            std::uint32_t matrixSpace,
                            const DrawBucketSource& drawSource,
                            void* sharedBindingState = nullptr);

    vk::Context* m_ctx = nullptr;
    ShadowPassConfig m_cfg;

    std::vector<ShadowTarget> m_targets;
    std::vector<ShadowAtlas> m_atlases;
    VkSampler m_sampler = VK_NULL_HANDLE;
    math::vec3 m_cascadeSplits = math::vec3(0.0f);

    std::unique_ptr<vk::Image> m_atlasStub;
    std::unique_ptr<vk::Image> m_depthStub;

    VkPipelineLayout m_opaquePipelineLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_maskedPipelineLayout = VK_NULL_HANDLE;

    // FrameDrawIndex::ShadowBucket is also the pipeline-family key. Keeping
    // classification and ownership on the same exhaustive 3-bit domain
    // (full/compact x single/double sided x opaque/alpha-tested) prevents a
    // new draw layout from silently falling through to an ABI-incompatible
    // shadow pipeline.
    static constexpr std::size_t kShadowPipelineCount =
        static_cast<std::size_t>(FrameDrawIndex::ShadowBucket::Count);
    std::array<std::unique_ptr<vk::Pipeline>, kShadowPipelineCount> m_shadowPipelines;
    // Non-compact 32B RigidVertex32 shadow pipelines indexed by (alphaTested << 1) | doubleSided.
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_rigid32ShadowPipelines;
    // Non-compact 64B StaticAffineInstance64 shadow pipelines indexed by
    // (rigid32 << 2) | (alphaTested << 1) | doubleSided.
    std::array<std::unique_ptr<vk::Pipeline>, 8> m_affine64ShadowPipelines;
    CommittedShaderArtifacts m_shaderArtifacts;
    bool m_shaderArtifactsReady = false;

    ShadowAtlasAdmission m_shadowAtlasAdmission{};
    std::uint64_t m_shadowAtlasLightsGeneration = 0;
    bool m_shadowAtlasAdmissionDirty = true;
    std::uint32_t m_ownedAtlasSize = 0;

    std::array<math::mat4, pbr::kMaxShadowedLights> m_shadowedLightMatrices{};
    std::array<std::array<math::vec4, pbr::kNumFrustumClipPlanes>, pbr::kMaxShadowedLights>
        m_shadowedLightFrustumPlanes{};
    std::uint32_t m_shadowedLightCount = 0;
    mutable std::array<math::mat4, pbr::kNumShadowCascades> m_cascadeLightMatrices{};
    mutable std::array<std::array<math::vec4, pbr::kNumFrustumClipPlanes>, pbr::kNumShadowCascades>
        m_cascadeFrustumPlanes{};
    mutable bool m_cascadeLightMatricesValid = false;

    mutable std::array<math::mat4, pbr::kNumShadowCascades> m_preparedCascadeMatrices{};
    mutable bool m_preparedCascadesValid = false;
    mutable std::uint32_t m_activeCascadeMask = kAllCascadesMask;

    struct SettledCascadeState {
        bool valid = false;
        bool completeCasterCoverage = false;
        std::uint64_t targetGeneration = 0;
        std::uint32_t viewCount = 0;
        math::vec3 toLight{0.0f, 1.0f, 0.0f};
        std::array<math::vec3, kMaxPresentationViews> eyes{};
        std::array<math::vec3, kMaxPresentationViews> forwards{};
        math::mat4 matrix{1.0f};
    };
    struct SettledCascadeSlot {
        std::array<SettledCascadeState, pbr::kNumShadowCascades> cascades{};
        std::uint32_t nextDistantCascade = 1U;
    };
    struct PendingCascadeSlot {
        bool prepared = false;
        bool completeCasterCoverage = false;
        std::uint32_t activeMask = 0U;
        std::uint32_t renderedMask = 0U;
        std::uint64_t targetGeneration = 0;
        std::uint32_t viewCount = 0;
        math::vec3 toLight{0.0f, 1.0f, 0.0f};
        std::array<math::vec3, kMaxPresentationViews> eyes{};
        std::array<math::vec3, kMaxPresentationViews> forwards{};
        std::array<math::mat4, pbr::kNumShadowCascades> matrices{};
    };
    std::vector<SettledCascadeSlot> m_settledSlots;
    mutable std::vector<PendingCascadeSlot> m_pendingSlots;
    void noteRecordedCascade(std::uint32_t frameIndex, std::uint32_t cascade) noexcept;

    std::string m_cascadeNames[pbr::kNumShadowCascades];
    std::string m_passCascadeNames[pbr::kNumShadowCascades];
    std::string m_atlasName;
    std::string m_passAtlasName;
    std::string m_passShadowMapsToReadName;

    // Resource identities are refreshed by registerResources() for the current
    // frame and then consumed directly by registerPasses().
    std::array<vk::ResourceID, pbr::kNumShadowCascades> m_cascadeResourceIds{};
    vk::ResourceID m_atlasResourceId = vk::kInvalidResourceID;
};

} // namespace mgfx
