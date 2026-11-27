#pragma once

#include "mgfx/Camera.h"
#include "mgfx/FogObservation.h"
#include "mgfx/FrameViews.h"
#include "mgfx/PostProcessTimeObservation.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/WaterReceiverSurface.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/ViewUniformPacker.h"
#include "mgfx/pbr/Weather.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/XRSwapchain.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace mgfx {
class Engine;
class IBLPass;
class PostProcessPipeline;
class ScenePass;
class ShadowPass;
namespace vk {
class Buffer;
class Context;
class DescriptorAllocator;
class Image;
}

class ViewOrchestrator {
public:
    // The renderer currently presents one mono view or a stereo pair.  Keep
    // this bound explicit: frame resources are allocated as frame × view,
    // and a future spectator view must deliberately expand that contract.
    static constexpr std::uint32_t kMaxPresentationViews = PresentationResourceKey::kMaxViews;

    struct ViewSnapshot {
        math::mat4 viewProjection{1.0f};
        math::mat4 view{1.0f};
        math::mat4 projection{1.0f};
        math::vec4 presentParams{}; // Exact packed direct-output shader inputs.
        math::vec2 projectionClipPlanes{};
        math::vec3 eyePos{0.0f, 1.5f, 4.5f};
        // Exact sanitized/quantized inputs from this view's packed block.
        math::vec3 packedEyePosition{}, packedKeyDirection{}, packedKeyRadiance{};
        math::vec2 packedFill{};
        FogObservationPlan fog{};
        PostProcessTimeObservation postTime{};
        // Monotonic renderer-owned sequence for this candidate frame. It is
        // committed only after FrameLoop reports queue acceptance; frame-slot
        // reuse is deliberately not a temporal identity.
        std::uint64_t renderSequence = 0;
        // True only when the immediately preceding accepted render belongs to
        // the same extent-owned target generation. Consumers such as velocity
        // reprojection may therefore reject stale history after resize/rebuild.
        bool temporalHistoryValid = false;
        FrameView frameView{}; // Exact current raster view, including jitter and clips.
    };

    // Stable producers referenced by the per-view descriptor set. These are
    // borrowed for one Engine generation; ViewOrchestrator owns only the set
    // layout, per-view UBOs and temporal camera history.
    struct DescriptorSources {
        std::span<const std::unique_ptr<vk::Buffer>> atmosphereBuffers;
        std::span<const std::unique_ptr<vk::Buffer>> lightsBuffers;
        std::span<const std::unique_ptr<vk::Buffer>> jointBuffers;
        std::span<const std::unique_ptr<vk::Buffer>> temporalRigidBuffers;
        ShadowPass* shadowPass = nullptr;
        // Required for composite. Direct generations must leave this null and
        // bind the existing black stub for the unconsumed opaque-scene sampler.
        PostProcessPipeline* postPipeline = nullptr;
        IBLPass* iblPass = nullptr;
        ScenePass* scenePass = nullptr;
        vk::Image* blackStubHDR = nullptr;
        bool shadowAtlasOwned = false;
        bool opaqueSceneCaptureOwned = false;
        bool bakedEnvironmentAmbient = false;
        std::span<const std::unique_ptr<vk::Buffer>> backgroundAtmosphereBuffers;
    };

    // Construction-owned scalar policy needed to pack ViewBlock. Keeping it
    // here avoids teaching the view scheduler about the entire Engine config.
    struct GenerationPolicy {
        bool cascadedShadows = false;
        float shadowZFar = 100.0f;
        float shadowFilterMode = 0.0f;
        // These booleans describe resource/feature admission for the whole
        // Engine generation. Scalar appearance tuning is frame-local below.
        bool volumetricLighting = false;
        bool volumetricClouds = false;
        // Accepted graph, never the unresolved construction request.
        PresentationPath presentationPath = PresentationPath::HdrComposite;
    };

    struct RuntimeTuning {
        float volumetricStrength = 0.0f;
        float volumetricHeightFalloff = 0.0f;
        float volumetricDistanceDensity = 0.0f;
        float volumetricBaseHeight = 0.0f;
        math::vec3 volumetricTint{1.0f};
        float volumetricNoiseAmplitude = 0.0f;
        float volumetricInScatterStrength = 0.0f;
        float volumetricPhaseG = 0.0f;
    };

    // Dynamic frame facts already resolved by Engine's authority snapshot.
    // The view layer combines these values with camera matrices; it does not
    // read mutable product/renderer policy through a back-door.
    struct FrameInputs {
        const pbr::LightsBlock* lightsBlock = nullptr;
        pbr::Weather weather{};
        math::vec3 firstDirToSun{0.0f, 1.0f, 0.0f};
        math::vec3 firstDirColor{0.0f};
        // Slice 78 — authored secondary directional fill for Stage-1.
        math::vec3 secondDirToLight{0.0f, 1.0f, 0.0f};
        math::vec3 secondDirColor{0.0f};
        bool hasSecondDir = false;
        float elapsedTime = 0.0f;
        bool taaEnabled = false;
        VkExtent2D sceneExtent{0, 0};
        RuntimeTuning tuning{};
        pbr::ViewPackerPresentInput present{};
        const vk::XRSwapchain::ViewPose* secondaryXrPose = nullptr;
        // Primary view inputs for the existing shared cascade calculation.
        const Camera* shadowCamera = nullptr;
        const vk::XRSwapchain::ViewPose* primaryXrPose = nullptr;
        bool clusteredVolumetricFogEnabled = false;
    };

    explicit ViewOrchestrator(vk::Context* context);
    ~ViewOrchestrator();

    void initialize();
    void allocate(uint32_t framesInFlight, vk::DescriptorAllocator* descriptorAllocator,
                  bool directOutput = false);
    void bindDescriptorSources(DescriptorSources sources, GenerationPolicy policy);
    void updateDescriptorSets(std::uint64_t targetGeneration);
    // Generation-sensitive image descriptors are rewritten only after the
    // owning frame slot's fence has completed. The target transaction publishes
    // storage through its existing owner; each slot then refreshes exactly once
    // before consuming that generation.
    void ensureTargetGenerationForFrame(std::uint32_t frameIndex,
                                        std::uint64_t targetGeneration) noexcept;
    // Rebind the joint SSBO descriptor for one fenced frame slot after lazy allocation.
    void rebindJointBuffer(std::uint32_t frameIndex) noexcept;
    // Active fenced slot only, after frame-pass admission and before recording.
    // Neutral bindings when no copy is admitted, even if storage is retained.
    void setOpaqueSceneSampling(std::uint32_t frameIndex, bool admitted) noexcept;

    // CPU preparation only: no writes to buffers or accepted/pending history.
    FrameView prepareView(const Camera& cam, std::uint64_t renderSequence,
                          PresentationExtent sceneExtent,
                          PresentationExtent outputExtent,
                          const vk::XRSwapchain::ViewPose* xrPose,
                          bool taaEnabled = false) const;

    ViewSnapshot writeViewUBO(const vk::FrameContext& fc, const FrameViews& family,
                              uint32_t viewSlot, const FrameInputs& frameInputs,
                              const math::vec4& deformation, float gustStrength,
                              std::uint64_t temporalViewEpoch, bool historyEnabled,
                              std::uint64_t meshGeneration);
    // Settle the temporal candidate staged while recording this frame slot.
    // `accepted` means vkQueueSubmit2 accepted the command buffer. Rejected
    // recording/submission must never advance previous-matrix or jitter state.
    void settleTemporalFrame(std::uint32_t frameIndex, bool accepted) noexcept;
    void validate(std::vector<std::string>& failures) const;

    VkDescriptorSetLayout layout() const { return m_viewSetLayout; }
    VkDescriptorSet viewSet(uint32_t frameIndex, uint32_t viewSlot) const {
        return m_viewSets[PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight)];
    }
    VkDescriptorSet translucentViewSet(uint32_t frameIndex, uint32_t viewSlot) const {
        return m_translucentViewSets[PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight)];
    }
    const std::vector<VkDescriptorSet>& viewSets() const { return m_viewSets; }
    VkDescriptorSet skyViewSet(uint32_t frameIndex, uint32_t viewSlot) const {
        return m_skyViewSets.at(PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight));
    }

    void setPlanarReflection(uint32_t frameIndex, uint32_t viewSlot,
                             VkImageView image, VkSampler sampler, const math::vec4& params);
    // Only call after the frame slot's fence has completed, during its active
    // recording attempt. The caller retains any selected native allocations.
    void setWaterReceivers(Engine& authority, uint32_t frameIndex, uint32_t viewSlot,
                           const WaterReceiverSurfaces& surfaces);

    vk::Buffer* viewBuffer(uint32_t frameIndex, uint32_t viewSlot) const {
        return m_viewBuffers[PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight)].get();
    }

    // Legacy callers intentionally observe the primary (mono/left) view.
    math::mat4 lastViewProjection() const {
        return m_committedTemporal[0].viewProjection;
    }
    math::mat4 lastView() const { return m_committedTemporal[0].view; }
    math::mat4 lastProjection() const { return m_committedTemporal[0].projection; }
    bool lastViewProjectionValid() const {
        return m_committedTemporal[0].valid;
    }
    [[nodiscard]] std::uint32_t viewCount() const noexcept { return m_committedViewCount; }
    float lastCamNear() const { return m_lastCamNear; }
    float lastCamFar() const { return m_lastCamFar; }

private:
    vk::Context* m_context = nullptr;
    DescriptorSources m_sources{};
    GenerationPolicy m_policy{};
    bool m_sourcesBound = false;
    std::uint32_t m_framesInFlight = 0;

    struct BoundViewDescriptorHandles {
        VkDescriptorSet dstSet = VK_NULL_HANDLE;
        VkDescriptorSet translucentSet = VK_NULL_HANDLE;
        VkDescriptorSet skySet = VK_NULL_HANDLE;
        VkBuffer backgroundAtmosphereBuffer = VK_NULL_HANDLE;
        VkBuffer atmosphereBuffer = VK_NULL_HANDLE;
        VkBuffer lightsBuffer = VK_NULL_HANDLE;
        VkBuffer viewBuffer = VK_NULL_HANDLE;
        VkBuffer jointBuffer = VK_NULL_HANDLE;
        VkBuffer temporalRigidBuffer = VK_NULL_HANDLE;
        VkBuffer planarBuffer = VK_NULL_HANDLE;
        VkBuffer clusterGridBuffer = VK_NULL_HANDLE;
        VkDeviceSize clusterGridRange = 0;
        VkBuffer clusterIndicesBuffer = VK_NULL_HANDLE;
        VkDeviceSize clusterIndicesRange = 0;
        VkSampler shadowSampler = VK_NULL_HANDLE;
        std::array<VkImageView, pbr::kNumShadowCascades> cascadeViews{};
        VkImageView shadowAtlasView = VK_NULL_HANDLE;
        VkSampler opaqueSceneSampler = VK_NULL_HANDLE;
        VkImageView opaqueSceneView = VK_NULL_HANDLE;
        VkSampler envSampler = VK_NULL_HANDLE;
        VkImageView envIrradianceView = VK_NULL_HANDLE;
        VkImageView envRadianceView = VK_NULL_HANDLE;
        VkSampler sscsSampler = VK_NULL_HANDLE;
        VkImageView sscsView = VK_NULL_HANDLE;
        VkSampler vrsSampler = VK_NULL_HANDLE;
        VkImageView vrsView = VK_NULL_HANDLE;
        VkImageLayout vrsLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        bool operator==(const BoundViewDescriptorHandles&) const noexcept = default;
    };

    VkDescriptorSetLayout m_viewSetLayout = VK_NULL_HANDLE;
    std::vector<std::unique_ptr<vk::Buffer>> m_viewBuffers;
    std::vector<std::unique_ptr<vk::Buffer>> m_planarBuffers;
    std::vector<pbr::ViewBlock> m_uploadedViewBlocks;
    std::vector<bool> m_uploadedViewBlockValid;
    std::vector<VkDescriptorSet> m_viewSets;
    std::vector<VkDescriptorSet> m_translucentViewSets;
    std::vector<VkDescriptorSet> m_skyViewSets;
    std::vector<BoundViewDescriptorHandles> m_boundViewHandles;
    std::vector<bool> m_receiverActive;
    std::vector<bool> m_planarReflectionActive;
    std::vector<std::uint64_t> m_descriptorTargetGenerations;
    std::vector<bool> m_opaqueSceneSamplingActive;

    void updateDescriptorSetsForFrame(std::uint32_t frameIndex) noexcept;

    struct TemporalViewState {
        math::mat4 viewProjection{1.0f};
        math::mat4 view{1.0f};
        math::mat4 projection{1.0f};
        math::vec2 jitter{0.0f};
        math::vec4 deformation{0.0f};
        float gustStrength = 0.0f;
        std::uint64_t viewEpoch = 0;
        // A material shader edit changes color correspondence even if view,
        // geometry and previous deformation remain identical.
        std::uint64_t meshGeneration = 0;
        std::uint64_t renderSequence = 0;
        std::uint64_t targetGeneration = 0;
        PresentationLayout layout = PresentationLayout::DesktopMono;
        std::uint32_t viewCount = 0;
        bool valid = false;
    };

    [[nodiscard]] std::size_t temporalKey(
        std::uint32_t frameIndex, std::uint32_t viewSlot) const noexcept {
        return PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    }

    // Accepted history is per logical view. Pending candidates are per
    // frame-slot x view because multiple command buffers may be in flight.
    // This explicitly separates temporal identity from reusable CPU slots.
    std::array<TemporalViewState, kMaxPresentationViews> m_committedTemporal{};
    std::vector<TemporalViewState> m_pendingTemporal;
    std::uint32_t m_committedViewCount = 0;
    float m_lastCamNear = 0.1f;
    float m_lastCamFar = 100.0f;

    math::vec3 m_cachedSplits = math::vec3(0.0f);
    std::array<math::mat4, pbr::kNumShadowCascades> m_cachedCascadeMats;
};

} // namespace mgfx
