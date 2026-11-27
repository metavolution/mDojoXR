#pragma once

// Small value contracts shared by Engine, DrawQueue and frame orchestration.
// These are intentionally independent from Engine ownership so pass schedulers
// can consume one immutable frame decision without reaching back into the
// facade's private state.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>

#include <vulkan/vulkan.h>

#include "mgfx/math/Types.h"
#include "mgfx/vk/Common.h"
#include "mgfx/FogObservation.h"
#include "mgfx/FramePassAdmissionPolicy.h"
#include "mgfx/NativeSampledImageView.h"
#include "mgfx/OpaqueSceneCapturePolicy.h"
#include "mgfx/PostProcessTimeObservation.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/ReflectionObservation.h"
#include "mgfx/TemporalHistoryAdmission.h"
#include "mgfx/TemporalDepthHistory.h"
#include "mgfx/WaterReceiverSurface.h"

namespace mgfx::vk {
class Buffer;
class Image;
}

namespace mgfx {

// Opaque payload for the optional procedural-world pass. Product/runtime code
// provides a descriptor set plus a compact push-constant value; the renderer
// never needs to know the mathematical meaning of those bytes.
struct ProceduralPayload {
    enum class Kind : std::uint8_t { None, Geometry, MistVolume };
    static constexpr std::size_t kPushConstantCapacity = 128;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    std::uint32_t pushConstantSize = 0;
    std::array<std::uint8_t, kPushConstantCapacity> pushConstants{};
    // Optional exact sampled-image identity. When present, ScenePass derives
    // its RenderGraph read from this same physical view that backed the
    // descriptor set; non-image procedural payloads leave it empty.
    NativeSampledImageView sampledImage{};
    // Optional complete descriptor/buffer/image bundle. Context must outlive it.
    std::shared_ptr<const void> resourceOwner;
    std::uint64_t retainedResourceBytes = 0;

    [[nodiscard]] static constexpr bool validPushConstantSize(std::uint32_t size) noexcept {
        return size <= kPushConstantCapacity && size % 4U == 0U;
    }
    [[nodiscard]] bool validPushConstants() const noexcept {
        return validPushConstantSize(pushConstantSize);
    }

    // Decode the existing producer ABI once when freezing the frame plan,
    // before choosing pass placement. Recording never reinterprets this word.
    [[nodiscard]] Kind kind() const noexcept {
        if (descriptorSet == VK_NULL_HANDLE) return Kind::None;
        constexpr std::uint32_t kMistStage = 0x4D495354U; // "MIST"
        constexpr std::size_t kStageOffset = 72U;
        std::uint32_t stage = 0U;
        if (pushConstantSize >= kStageOffset + sizeof(stage)
            && pushConstantSize <= pushConstants.size()) {
            std::memcpy(&stage, pushConstants.data() + kStageOffset, sizeof(stage));
        }
        return stage == kMistStage ? Kind::MistVolume : Kind::Geometry;
    }

    template <typename T>
    void setPushConstants(const T& data) {
        static_assert(sizeof(T) <= kPushConstantCapacity,
                      "Push constants exceed maximum 128 bytes");
        static_assert(sizeof(T) % 4U == 0U,
                      "Push constant size must be a multiple of 4 bytes");
        pushConstantSize = static_cast<std::uint32_t>(sizeof(T));
        std::memcpy(pushConstants.data(), &data, sizeof(T));
    }
};

// Optional presentation-only camera-independent environment volume. This is a
// sibling lane to ProceduralPayload rather than another simulation authority:
// applications may bind it around mesh rooms, procedural worlds, or both.
struct EnvironmentVolumePayload {
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    NativeSampledImageView sampledImage{};
    std::shared_ptr<const void> resourceOwner;
    std::uint64_t retainedResourceBytes = 0;
    [[nodiscard]] bool valid() const noexcept {
        return descriptorSet != VK_NULL_HANDLE && sampledImage.valid()
            && static_cast<bool>(resourceOwner);
    }
};

// One post-collection execution decision. Engine computes this exactly once
// from immutable generation ownership + current draw demand + resource
// readiness; every downstream pass consumes the same value.
struct FrameRenderPlan {
    // Frozen after collection; native owners are retained by the frame lease.
    // Graph consumers must match the producer's exact current-epoch bindings.
    WaterReceiverSurfaces waterReceivers{};
    ProceduralPayload proceduralPayload;
    EnvironmentVolumePayload environmentVolumePayload;
    ProceduralPayload::Kind primaryKind = ProceduralPayload::Kind::None;
    // Renderer-local truth about whether this frame can safely sample an
    // accepted color predecessor; rejection selects a current-frame TAA fallback.
    TemporalHistoryAdmission temporalHistory{};

    bool hasOpaqueMeshDraws = false;
    bool hasGenericCullingDraws = false;
    bool writeNormalGBuffer = false;
    bool writeVelocityBuffer = false;
    bool postNeedsDepth = false;

    // Effective per-frame optional work: requested ownership + current draw
    // demand + runtime readiness, so downstream passes never reconstruct a
    // partial enable condition.
    bool refractionEnabled = false;
    bool hasTranslucent = false;
    bool hasRefractionConsumers = false;
    bool hasPlanarReflectionConsumers = false;
    bool hasSurfaceOnlyPlanarConsumers = false;
    bool translucentPipelinesAvailable = false;
    bool refractionPipelinesAvailable = false;
    bool translucentEnabled = false;
    bool hasShadowCasters = false;
    bool shadowPipelinesAvailable = false;
    bool shadowsEnabled = false;
    EffectiveFrameFeatureSummary featureSummary{};
};

// The opaque path is intentionally split into two visibility phases. Early
// playback includes both direct opaque work and generic-culling work. Late
// playback is a refinement pass and may replay only the generic-culling stream;
// direct/external work has no HZB history and must never be shaded twice.
// Values intentionally match culling.comp's public cullMode ABI.
enum class OpaqueDrawPhase : std::uint32_t {
    Early = 1u,
    Late = 2u,
};

// Per-view graph resource names. They are values, not scheduler internals:
// passes need stable logical identities but must not depend on FrameOrchestrator
// just to name their inputs/outputs.
struct FrameViewNames {
    std::string passPrefix;
    std::string nameHDRTarget;
    // Separate only for multisampled composite raster; HDRTarget stays the
    // single-sample observation consumed by all post stages.
    std::string nameHDRRaster;
    std::string nameDepth;
    // Distinct only for the conservative 4x early-depth resolve used by HZB.
    std::string nameHZBDepth;
    std::string nameTranslucentDepth;
    std::string nameOpaqueCopy;
    std::string nameOpaqueDepth;
    std::string nameOpaqueDepthInterval;
    std::string nameNormal;
    std::string nameVelocity;
    std::string nameExpectedPreviousDepth;
    std::string nameCulling;
    std::string nameVisibilityHistory;
    std::string nameEarlyIndirect;
    std::string nameLateIndirect;
    std::string nameOpaqueScene;
    std::string nameTranslucentScene;
    std::string nameTextOverlay;
    std::string nameTarget;
    std::string nameFinalTransition;
    std::string nameDirectColor;
    std::string nameDirectScene;
    std::string nameDensityMap;

    std::string nameTAA;
    std::string nameTAATarget;
    std::array<std::string, 2> nameTAAHistory;
    std::array<std::string, 2> nameTAADepthHistory;
    std::string nameBloom;
    std::string nameBloomTarget;
    std::string nameAutoExposure;
    std::string namePostProcess;
    std::string namePostComposition;
    std::string namePostComposedTarget;

    std::string nameLightCull;
    std::string nameClusterGrid;
    std::string nameClusterIndices;
    std::string nameClusterLightGrid;
    std::string nameClusterLightIndices;
    std::string nameEarlyCull;
    std::string nameEarlyOpaqueScene;
    std::string nameOpaqueSceneCopy;
    std::string nameProceduralWorld;
    std::string nameMistVolume;
    std::string nameEnvironmentVolume;
    std::string nameHZBPyramid;
    std::string nameHZBBuild;
    std::string nameVRSGenerate;
    std::string nameSSCS;
    std::string nameVolumetricFog;
    std::string nameVolumetricFogAccum;
    std::string nameFogViewUniform;
    std::string nameLateCull;
    std::string nameLateOpaqueScene;
    std::string nameReflectionHdr;

    void init(const std::string& prefix);
};

// Stable graph-name vocabulary for one scheduler. Values are prepared once;
// lookup borrows a name set without allocation or mutation during a frame.
class FrameViewNameSet {
public:
    FrameViewNameSet();
    [[nodiscard]] const FrameViewNames& get(std::uint32_t viewSlot,
        std::uint32_t viewCount, bool useXR = false, bool sharedTarget = false) const;

private:
    FrameViewNames m_mono;
    FrameViewNames m_left;
    FrameViewNames m_right;
    FrameViewNames m_sbsLeft;
    FrameViewNames m_sbsRight;
    FrameViewNames m_xrSharedLeft;
    FrameViewNames m_xrSharedRight;
};

// Borrowed attachment identity, without allocation or layout ownership. Layout
// transitions remain RenderGraph's responsibility.
struct FrameImageTarget {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;

    [[nodiscard]] bool valid() const noexcept {
        return image != VK_NULL_HANDLE && view != VK_NULL_HANDLE;
    }
};

// Snapshot of the committed scene attachments for one retired frame slot and
// resource view. It is distinct from the acquired presentation image below:
// composite renders a full offscreen image even for a half-width SBS viewport.
// Engine keeps this value alive through synchronous graph execution. No callback
// needs to fetch these attachments again from a mutable target owner.
struct FrameSceneTargets {
    PresentationResourceKey key{};
    VkExtent2D extent{0, 0};
    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    FrameImageTarget color;
    // Raster attachment, retained across opaque/translucent scopes.
    FrameImageTarget depth;
    // Single-sample early opaque observation. Aliases depth at 1x; at 4x
    // MAX-resolves all samples including clear 1.0. Never post surface depth.
    FrameImageTarget hzbDepth;
    // Empty at1x. Direct MSAA resolves to the acquired output; composite MSAA
    // resolves to the owned single-sample HDR observation used by post stages.
    FrameImageTarget colorResolve;
    FrameImageTarget normal;
    FrameImageTarget velocity;
    FrameImageTarget opaqueCopy;
    FrameImageTarget densityMap;
    bool postReadsDepth = false;
    // Actual committed capture layout, frozen with its image identity. Empty
    // extent/mip count means absent storage, independent of current demand.
    OpaqueSceneCaptureMode opaqueCaptureMode = OpaqueSceneCaptureMode::HalfResolutionPyramid;
    VkExtent2D opaqueCopyExtent{0, 0};
    std::uint32_t opaqueCopyMipLevels = 0;
    // Scalar aliases raster depth at1x;4x uses a separate completed-opaque
    // RG32F min/max observation. Neither is the early HZB snapshot.
    FrameImageTarget opaqueDepth;
    OpaqueDepthEncoding opaqueDepthEncoding = OpaqueDepthEncoding::Scalar;
    // Mixed composite mode resolves completed opaque depth with MIN for the
    // single-sample sorted translucent scope. Uniform recipes alias raster depth.
    FrameImageTarget translucentDepth;
    VkSampleCountFlagBits translucentSamples = VK_SAMPLE_COUNT_1_BIT;
    // Rigid temporal observations share the owner's immutable layout. The
    // split layout has a fourth R32F color attachment; other layouts omit it.
    FrameImageTarget expectedPreviousDepth;
    TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
};

// Graph resource identities resolved exactly once when the per-view render
// targets are registered. Downstream scene/post/text stages consume these
// handles directly; strings remain diagnostics, not hot-path coupling.
struct FrameViewResources {
    vk::ResourceID hdrTarget = vk::kInvalidResourceID;
    vk::ResourceID depth = vk::kInvalidResourceID;
    vk::ResourceID hzbDepth = vk::kInvalidResourceID;
    vk::ResourceID translucentDepth = vk::kInvalidResourceID;
    vk::ResourceID opaqueCopy = vk::kInvalidResourceID;
    vk::ResourceID opaqueDepth = vk::kInvalidResourceID;
    vk::ResourceID normal = vk::kInvalidResourceID;
    vk::ResourceID velocity = vk::kInvalidResourceID;
    vk::ResourceID target = vk::kInvalidResourceID;
    vk::ResourceID planarReflection = vk::kInvalidResourceID;
    vk::ResourceID environmentIrradiance = vk::kInvalidResourceID;
    vk::ResourceID environmentRadiance = vk::kInvalidResourceID;
};

// A graph-recording selection, not a completed submission receipt. Native
// ownership stays in the selected post target generation through completion.
struct FrameSceneColorObservation {
    vk::ResourceID resource = vk::kInvalidResourceID;
    VkImage image = VK_NULL_HANDLE;
    VkImageView imageView = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::uint32_t frameIndex = 0;
    std::uint32_t viewSlot = 0;
    std::uint64_t targetGeneration = 0;
    std::uint64_t renderSequence = 0;
    ReflectionRoute reflections = ReflectionRoute::Disabled;
};

struct FrameFogVolumeObservation {
    FogVolumeIdentity identity{};
    vk::ResourceID resource = vk::kInvalidResourceID;
    VkImage image = VK_NULL_HANDLE;
    VkImageView imageView = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

// One resolved renderer view after transport layout + camera publication.
// The record contains only borrowed Vulkan handles and value matrices; resource
// lifetime stays with FrameLoop, the selected target owner and ViewOrchestrator.
struct FrameViewContext {
    std::uint32_t eyeIndex = 0;
    std::uint32_t resourceViewSlot = 0;
    std::uint32_t viewCount = 1;
    bool useXR = false;

    const FrameViewNames* names = nullptr;
    VkImage targetImage = VK_NULL_HANDLE;
    VkImageView targetImageView = VK_NULL_HANDLE;
    VkImageView stereoArrayTargetImageView = VK_NULL_HANDLE;
    FrameImageTarget densityMap{};
    VkExtent2D extent{0, 0};
    VkOffset2D offset{0, 0};
    FrameSceneTargets sceneTargets;
    VkDescriptorSet viewSet = VK_NULL_HANDLE;

    // Matrices exactly match the published view UBO and are reused for CPU/GPU
    // culling and per-view translucent ordering.
    // Types are included through Vulkan-independent math aliases below.
    math::mat4 viewProj{1.0f};
    math::mat4 view{1.0f};
    math::mat4 proj{1.0f};
    // Pre-extracted Gribb-Hartmann frustum clip planes (`proj * view`) computed
    // once per eye in `Engine::runFrameFamily` and shared across `ScenePass`
    // (EarlyOpaque, LateOpaque, Translucent CPU frustum admission) and `CullingPass`
    // (EarlyCull and LateCull GPU push-constant packing).
    math::vec4 frustumPlanes[6]{};
    bool frustumPlanesValid = false;
    std::uint32_t cullingViewIndex = 0;
    // Direct Engine sky uses the background atmosphere, while mesh keeps its
    // tier-gated ambient buffer. Standalone low-level callers may use viewSet
    // for both when that descriptor already contains the intended background.
    VkDescriptorSet skyViewSet = VK_NULL_HANDLE;
    // Composite refraction/reflection descriptors are bound only by blended
    // draws; opaque rendering must not sample its own writable attachments.
    VkDescriptorSet translucentViewSet = VK_NULL_HANDLE;

    // --- Experimental per-view lanes (merged 2026-11-06) -------------------
    // Field mapping for code ported from experimental's FrameViewContext:
    //   exp sceneExtent    -> sceneTargets.extent   (offscreen raster grid)
    //   exp outputExtent   -> extent                (presentation rectangle)
    //   exp outputOffset   -> offset
    //   exp depthImage/View -> sceneTargets.depth.image / .view
    // Identity of the coherent extent-owned resource family selected before
    // graph construction; a view never mixes resources of two generations.
    std::uint64_t targetGeneration = 0;
    // Renderer-owned temporal identity; advances only after an accepted submit.
    std::uint64_t renderSequence = 0;
    // Matrix/jitter history validity for this candidate.
    bool temporalHistoryValid = false;
    // Content-level admission resolved from the frozen frame plan.
    TemporalHistoryAdmission temporalHistory{};
    FrameViewResources resources{};
    FrameSceneColorObservation sceneColor{};
    FogObservationPlan fog{};
    PostProcessTimeObservation postTime{};
    std::optional<float> planarReflectionPlane;
    float planarReflectionScale = 0.25f;
    FrameFogVolumeObservation fogVolume{};
    // Authoritative clip range for cluster slicing (camera-distance space).
    float zNear = 0.1f;
    float zFar = 100.0f;
};

// Transfer-queue release records. Shared ownership anchors keep native objects
// alive until the frame-boundary graphics acquire is recorded.
struct ImageAcquire {
    std::shared_ptr<vk::Image> image;
    VkPipelineStageFlags2 dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 dstAccessMask = VK_ACCESS_2_NONE;
};

struct BufferAcquire {
    std::shared_ptr<vk::Buffer> buffer;
    std::size_t offset = 0;
    std::size_t size = 0;
    VkPipelineStageFlags2 dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 dstAccessMask = VK_ACCESS_2_NONE;
};

} // namespace mgfx
