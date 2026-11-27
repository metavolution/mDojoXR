#pragma once
// Declared engine baseline: mGFX-v0.2.0-alpha01 (2026-11-10).
// mgfx/Engine.h — high-level façade tying every subsystem together.

#include "mgfx/Version.h"
#include "mgfx/DrawCommandCounts.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/ShaderArtifactReport.h"
#include "mgfx/GraphicsImport.h"
#include "mgfx/FrameGraphContributionBudget.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/ShadowAtlasAdmission.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mgfx/Camera.h"
#include "mgfx/DeformationFrameIntent.h"
#include "mgfx/DrawCapacity.h"
#include "mgfx/Drawable.h"
#include "mgfx/EnvironmentIblPolicy.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/FramePassAdmissionPolicy.h"
#include "mgfx/FrameRenderPlan.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/IRenderPass.h"
#include "mgfx/IndirectDrawRecordingPolicy.h"
#include "mgfx/MeshAmbientProbe.h"
#include "mgfx/MeshRecipeReport.h"
#include "mgfx/NativeSampledImageView.h"
#include "mgfx/OpaqueSceneCapturePolicy.h"
#include "mgfx/PostProcessConfig.h"
#include "mgfx/PostProcessFrameIntent.h"
#include "mgfx/PostProcessSettingsError.h"
#include "mgfx/PresentationAttachmentPolicy.h"
#include "mgfx/PresentationExtentPolicy.h"
#include "mgfx/PresentationFramePlan.h"
#include "mgfx/PresentationOutputLayout.h"
#include "mgfx/PresentationResourceRefresh.h"
#include "mgfx/RenderOwnershipDrift.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/RenderTargetRebuildPolicy.h"
#include "mgfx/RenderTelemetry.h"
#include "mgfx/SceneColorProbe.h"
#include "mgfx/SceneAdoptionCapacity.h"
#include "mgfx/SceneExtentPolicy.h"
#include "mgfx/SceneTargetLifecycle.h"
#include "mgfx/SceneTargetShape.h"
#include "mgfx/ShadowOwnershipPolicy.h"
#include "mgfx/ShadowPassConfig.h"
#include "mgfx/SubmissionRetirementQueue.h"
#include "mgfx/TemporalHistoryAdmission.h"
#include "mgfx/TemporalRigidHistory.h"
#include "mgfx/TextPassConfig.h"
#include "mgfx/TransferAcquireQueue.h"
#include "mgfx/WaterReceiverSurface.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/math/Types.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/CameraSnapshot.h"
#include "mgfx/pbr/EnvironmentCubePayload.h"
#include "mgfx/pbr/IBLBakeDriver.h"
#include "mgfx/pbr/IBLBakeScheduler.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/Material.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/RenderSchemaValidator.h"
#include "mgfx/pbr/Tonemap.h"
#include "mgfx/pbr/Weather.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/TexturePayload.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Font.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/XRSwapchain.h"

namespace mgfx {

class GraphicsImportQueue;
class DrawQueue;
class MaterialLibrary;
class ScenePass;
class TextPass;
class FrameOrchestrator;
class ShadowPass;
class PostProcessPipeline;
class MeshPass;
class PlanarReflectionPass;
class PostProcessPass;
class Engine;
class BloomPass;
class HDRPass;
class IBLPass;
class ViewOrchestrator;
class DirectForwardTargets;
class DigitalPanel;
struct DigitalPanelDescription;
struct BloomPassConfig;
struct ShadowPassConfig;

namespace vk { class RenderGraph; }
namespace scene { struct Scene; struct SceneHandle; class ISceneContributor; }

class Engine {
public:
    // Committed Direct attachment allocations retained by this Engine.
    struct DirectTargetAllocationStats {
        std::uint64_t allocationBytes = 0, lazyAllocationBytes = 0;
        std::size_t imageCount = 0, transientImageCount = 0;
    };
    [[nodiscard]] std::optional<DirectTargetAllocationStats>
        retainedDirectTargetAllocationStats() const noexcept;

    // FrameSlotBufferCache traffic only.
    struct CacheUploadCounters {
        std::atomic<std::uint64_t> hostWrittenBytes{0}, stagingCopyBytes{0}, deviceCopyBytes{0};
    };
    struct CacheUploadSnapshot {
        std::uint64_t hostWrittenBytes = 0, stagingCopyBytes = 0, deviceCopyBytes = 0;
    };
    [[nodiscard]] std::shared_ptr<CacheUploadCounters> cacheUploadCounters() const noexcept {
        return m_cacheUploadCounters;
    }
    [[nodiscard]] CacheUploadSnapshot cacheUploadSnapshot() const noexcept {
        return {m_cacheUploadCounters->hostWrittenBytes.load(std::memory_order_relaxed),
                m_cacheUploadCounters->stagingCopyBytes.load(std::memory_order_relaxed),
                m_cacheUploadCounters->deviceCopyBytes.load(std::memory_order_relaxed)};
    }

    using MeshAmbientProbe = mgfx::MeshAmbientProbe;

    void setProceduralPayload(const ProceduralPayload& payload);
    // Media payloads retain their complete descriptor/image/buffer bundle.
    // Producers declare the sampled field's exact named image each graph epoch
    // before scene consumption; Direct generations reject nonempty payloads.
    void setEnvironmentVolumePayload(const EnvironmentVolumePayload& payload);

    friend class Drawable;

    ViewOrchestrator* viewOrchestrator() const { return m_viewOrchestrator.get(); }
    [[nodiscard]] const EnvironmentIblPlan& environmentIblPlan() const noexcept {
        return m_environmentIblPlan;
    }

    // Core render loop
    void render(const scene::Scene& scene, const RenderQuality& quality = RenderQuality::standard());

    struct Config {
        RenderQuality quality{};
        float sceneRenderScale = 1.0f;
        PresentationOutputLayout desktopOutputLayout = PresentationOutputLayout::Unknown;
        bool enableDirectForward = false;
        bool autoOptimizeDirectForwardScenes = true;
        bool inlineUnlitMaterials = false;
        MeshAmbientProbe meshAmbientProbe = MeshAmbientProbe::Stable;
        MeshRecipeCapabilities meshRecipes{};
        std::shared_ptr<const pbr::EnvironmentCubePayload> environmentIblPayload;

        int           windowWidth  = 2560;
        int           windowHeight = 1440;
        const char*   windowTitle  = "mGFX";
        void* androidVm = nullptr;
        void* androidActivity = nullptr;

        std::vector<const char*> instanceExtensions;
        std::function<VkSurfaceKHR(VkInstance)> surfaceFactory;
        std::function<std::pair<int, int>()> framebufferSizeProvider;
        std::function<bool()> shouldCloseCallback;
        std::function<void()> pollEventsCallback;
        std::function<void()> waitEventsCallback;
        std::function<bool()> consumeResizedCallback;

        std::uint32_t framesInFlight = 2;
        std::uint32_t maxMaterials   = 64;
        std::uint32_t maxJointMatrices = 262144;
        std::uint32_t maxJointPalettes = 256;
        std::uint32_t maxFrameImageLeases = 128;
        std::uint64_t maxFrameImageLeaseBytes = 256ULL * 1024ULL * 1024ULL;
        std::uint32_t maxFramePayloadLeases = 16;
        std::uint64_t maxFramePayloadLeaseBytes = 256ULL * 1024ULL * 1024ULL;
        IndirectDrawRecordingPolicy indirectDrawRecording{};
        std::uint64_t maxPlanarReflectionBytes = 256ULL * 1024ULL * 1024ULL;
        bool planarReflectionVertexClipping = true;
        // Cold opt-in: registry lights, mapped shadows and environment IBL in
        // reflected views. Default retains the bounded Studio recipe.
        bool planarReflectionFullLighting = false;
        std::uint32_t maxGraphicsImports = 1024;
        VkDeviceSize maxUploadStagingBytes = 256ULL * 1024ULL * 1024ULL;
        std::size_t maxUploadStagingBlocks = 64;
        std::size_t uploadStagingBlockBytes = 16ULL * 1024ULL * 1024ULL;
        // Cold logical scene payload admission: uploaded mesh vertices/indices,
        // selected full instance records, joint matrices, and cooked textures.
        // Textures count per source slot even when cached/aliased. This excludes
        // metadata, temporary copies, codec scratch, staging and driver overhead;
        // it is independent of the concurrent texture workspace limit below.
        std::size_t maxSceneAdoptionPayloadBytes = 1024ULL * 1024ULL * 1024ULL;
        std::size_t maxDecodedTextureBytes = 256ULL * 1024ULL * 1024ULL;
        std::size_t maxConcurrentDecodedTextureBytes = 256ULL * 1024ULL * 1024ULL;
        // Logical decoded + cooked texture preparation bytes in flight for a
        // source whose shape stays stable after probing. Codec internals,
        // encoded storage, allocator overhead and GPU upload staging are separate; changing
        // encoded input can transiently exceed this before decode rejects it.
        std::size_t maxTexturePreparationWorkspaceBytes = 512ULL * 1024ULL * 1024ULL;
        std::uint32_t maxTextureDimension = 16384;
        // Limits queued/running upload-job bodies in one owner-thread adoption:
        // decoded/prepared textures, meshes, and the static instance stream.
        // Also bounds retained future slots; collected worker errors survive
        // until final retirement. GPU transfers, task-wrapper release and
        // unrelated TaskGraph work remain separate.
        std::uint32_t maxAdoptionJobs = 4;
        // Opt-in semantic normal-map mip policy for decoded Normal-role textures
        // referenced exclusively by base or clearcoat normal material slots.
        // False preserves legacy renormalized Direction mips.
        bool adoptNormalMeanMips = false;
        std::uint32_t maxRetiredScenes = 32;
        VkDeviceSize maxGraphicsImportBytes = VkDeviceSize{2} * 1024 * 1024 * 1024;
        std::uint32_t maxInstancesPerFrame = 4096;
        std::uint32_t maxDrawItemsPerFrame = kDefaultDrawItemCapacity;
        std::uint32_t maxCullingDrawsPerFrame = FrameDrawIndex::kDefaultCullingDrawCapacity;
        TransferAcquireCapacity transferAcquireCapacity{};
        // Cold CPU reservation for host-owned graph declarations. Zero keeps
        // the renderer's built-in envelope and does not enable any GPU effect.
        FrameGraphContributionBudget frameGraphContribution{};
        std::uint32_t maxTemporalRigidObjects = 4096;
        // Opt in to direct playback when both generic opaque workload measures
        // are below their thresholds. Either zero threshold keeps eager HZB.
        bool adaptiveGenericHzb = false;
        std::uint32_t minGenericDrawsForTwoPhaseHzb = 128U;
        std::uint64_t minGenericIndicesForTwoPhaseHzb = 196608ULL;
        VkClearColorValue clearColor = { { 0.06f, 0.07f, 0.09f, 1.0f } };

        ShadowPassConfig shadow;

        OpaqueSceneCaptureMode opaqueSceneCaptureMode = OpaqueSceneCaptureMode::HalfResolutionPyramid;
        // Depth-qualified TAA is an explicit construction-time experiment.
        TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
        // One opaque canonical direct wind draw, optionally with proven rigid
        // companions. Requires a depth layout, stable nonzero object revision
        // and a nonzero DeformationFrameIntent::temporalViewEpoch.
        bool temporalWindPilot = false;
        // CPU-authored stable instance batches require depth-qualified TAA;
        // they cannot be combined with the direct wind pilot.
        bool temporalInstancesEnabled = false;
        PostProcessConfig postProcess;

        TextPassConfig text;

        bool validateShaderContract        = false;
        const char* shaderSourceDir         = nullptr;

        bool gpuPassTimingEnabled          = false;
        bool backgroundSkyEnabled          = false;
        float backgroundSunSuppression     = 0.0f;
        bool directionalPairLighting       = false;
        float directionalPairAmbientStrength = 0.0f;
        bool clusteredStudioPbr            = false;

        bool analyticUnlitGuides = false;
        bool texturedUnlitMaterials = false;
        bool digitalPanels = false;
        // Construction-owned instance ABI selection. Full-layout-only consumers
        // can omit compact mesh/reflection pipelines; compact draws then fail
        // during frame classification. Reconstruct Engine to change this choice.
        bool compactInstancePipelines = true;
        // Construction-owned main opaque masking support. False omits its mesh
        // families and rejects main-view masked opaque draws during classification;
        // translucent masking, masked shadows and reflection fallback stay available.
        bool opaqueAlphaMaskPipelines = true;
    };

    explicit Engine(vk::Context& ctx, vk::FrameLoop& loop, const Config& cfg);
    Engine(vk::Context& ctx, vk::Swapchain& swap, vk::FrameLoop& loop, const Config& cfg);
    ~Engine();
    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;

    [[nodiscard]] const Config& config() const noexcept { return m_cfg; }
    [[nodiscard]] DrawCommandCounts meshDrawCommandCounts() const noexcept;
    [[nodiscard]] std::uint64_t gpuTimingRendererId() const noexcept { return m_gpuTimingRendererId; }
    [[nodiscard]] const PresentationPathPlan& presentationPathPlan() const noexcept {
        return m_presentationPathPlan;
    }
    [[nodiscard]] FrameDrawIndex::CullingAdmission cullingAdmission() const noexcept {
        return m_frameDrawIndex.cullingAdmission();
    }

    [[nodiscard]] MeshRecipeReport meshRecipeReport() const;
    // Explicit cold additive preparation, outside frame recording on the owner
    // thread. Requires a cold strategy, construction-declared allowed lanes and
    // opaque-only rendering without literal authoring in this bounded slice.
    // Pending/Refused leaves pipelines, reports and classifier admission intact.
    // Known in-flight work retains its existing slots; no GPU wait is added.
    [[nodiscard]] MeshSolidPreparationResult prepareOpaqueSolidRecipes(
        std::uint32_t lanes, std::uint32_t maxNewPipelines);
    // Cold copy of the committed main solid/mask family requirements only.
    // Other mesh families and renderer passes need additional shader artifacts.
    [[nodiscard]] OrdinaryOpaqueShaderArtifacts ordinaryOpaqueShaderArtifacts() const;
    // Cold union of all committed main and currently existing planar-reflection
    // MeshPass families. Does not create lazy owners or include other passes.
    [[nodiscard]] MeshShaderArtifacts meshShaderArtifacts() const;
    // Cold union of current main/reflection mesh, scene sky and final-post
    // owners. Includes committed slots even when a frame does not use them.
    // Excludes other scene/post stages, startup, application and future lazy
    // requirements; this is NOT a complete renderer/application manifest.
    // Call at an externally synchronized boundary; no lazy owners are created.
    [[nodiscard]] CommittedShaderArtifacts meshSkyPostShaderArtifacts() const;
    // Cold current-owner subset: generic culling and its committed HZB extent
    // generation. Does not create lazy/pending owners or cover other stages.
    // Call at an externally synchronized boundary, as for the reports above.
    [[nodiscard]] CommittedShaderArtifacts genericCullingShaderArtifacts() const;
    // Coverage of current Engine-owned pipeline owners. Shader-free owners and
    // active owners lacking reports are distinct; requirements() refuses gaps.
    // Pending/retired generations, application owners and future lazy demand
    // remain outside this cold, externally synchronized snapshot.
    [[nodiscard]] ShaderArtifactReport shaderArtifactReport() const;
    // Actual startup validator inputs/probes, if validation was configured.
    // No revalidation or filesystem reads occur when observing this receipt.
    [[nodiscard]] const std::optional<pbr::ShaderContractReport>& shaderContractReport() const noexcept {
        return m_shaderContractReport;
    }
    [[nodiscard]] MeshLiteralReloadResult reloadMeshShaderLiterals();
    [[nodiscard]] bool requestSceneRenderScale(float scale) noexcept;
    [[nodiscard]] float requestedSceneRenderScale() const noexcept {
        return m_sceneTargets.requestedRenderScale();
    }
    [[nodiscard]] float effectiveSceneRenderScale() const noexcept {
        return m_sceneTargets.effectiveRenderScale();
    }
    [[nodiscard]] bool requestSceneColorProbe() noexcept;
    // Progress requires eligible frames and submission completion. A host that
    // stops rendering can cancel without waiting for the GPU; frame leases keep
    // any recorded readback storage alive until safe retirement.
    [[nodiscard]] bool cancelSceneColorProbe() noexcept;
    [[nodiscard]] std::optional<SceneColorProbeResult> takeSceneColorProbeResult() noexcept;
    [[nodiscard]] bool sceneRenderScaleRequestPending() const noexcept {
        return m_sceneTargets.scaleRequestPending();
    }
    // Admitted target capacity, independent of the latest submitted eye count.
    // Slots outside it report a 1x1 sentinel, even if storage is retained.
    [[nodiscard]] VkExtent2D sceneRenderExtent(std::uint32_t viewSlot = 0) const noexcept {
        if (viewSlot >= PresentationResourceKey::kMaxViews) {
            return {1u, 1u};
        }
        const auto extent = m_sceneTargets.shape().storageExtent(viewSlot);
        return extent.width != 0 ? extent : m_sceneExtent;
    }
    [[nodiscard]] const SceneTargetShape& sceneTargetShape() const noexcept {
        return m_sceneTargets.shape();
    }
    [[nodiscard]] std::uint64_t sceneTargetGeneration() const noexcept {
        return m_sceneTargets.generation();
    }
    [[nodiscard]] bool sceneTargetRequestBlocked() const noexcept {
        return m_sceneTargets.requestBlocked();
    }
    // Last successfully collected completed sample. It may precede the most
    // recent submission; join by serial and check sampled/truncated, not age.
    [[nodiscard]] const RenderFrameGpuTelemetry& lastRenderGpuTelemetry() const noexcept;
    [[nodiscard]] const RenderFrameSubmissionObservation& lastRenderSubmissionObservation() const noexcept {
        return m_lastRenderSubmissionObservation;
    }
    [[nodiscard]] bool gpuPassTimingEnabled() const noexcept;
    [[nodiscard]] const PresentationAttachmentPlan& presentationAttachmentPlan() const noexcept {
        return m_presentationAttachmentPlan;
    }
    [[nodiscard]] const ShadowOwnershipPlan& shadowOwnershipPlan() const noexcept {
        return m_shadowOwnershipPlan;
    }
    [[nodiscard]] const ShadowAtlasAdmission& shadowAtlasAdmission() const noexcept;
    [[nodiscard]] bool temporalInstancesEnabled() const noexcept { return m_temporalInstancesEnabled; }

    // Update the baseline for the next frame. During collection/recording the
    // current frame keeps its already-resolved settings; ownership errors are
    // still reported immediately. Getters return this requested baseline.
    void setPostProcessSettings(const PostProcessConfig& settings);
    [[nodiscard]] const PostProcessConfig& postProcessSettings() const noexcept {
        return m_runtimePostProcess;
    }
    [[nodiscard]] RenderOwnershipDrift
    assessQualityOwnership(const RenderQuality& requested) const;

    void setAtmosphere(const pbr::Atmosphere& a);
    void setWeather(const pbr::Weather& w) noexcept;
    void setPlanarReflectionPlane(std::optional<float> plane, float linearScale = 0.25f) noexcept {
        m_planarReflectionPlane = plane;
        m_planarReflectionScale = linearScale;
    }
    [[nodiscard]] std::optional<float> planarReflectionPlane() const noexcept { return m_planarReflectionPlane; }
    [[nodiscard]] bool setDirectionalShadowCasterBounds(
        std::optional<FrameShadowCasterBounds> bounds) noexcept;
    [[nodiscard]] std::optional<FrameShadowCasterBounds> directionalShadowCasterBounds() const noexcept {
        return m_directionalShadowCasterBounds;
    }
    [[nodiscard]] std::uint64_t planarReflectionBytes() const noexcept;
    [[nodiscard]] bool planarReflectionSolidVertexClipAvailable() const noexcept;
    [[nodiscard]] std::uint32_t planarReflectionClipFallbackRecipes() const noexcept;
    struct OpaqueSceneAllocationBytes {
        std::uint64_t active = 0;
        std::uint64_t liveIncludingCandidateAndRetired = 0;
        std::uint64_t peakIncludingCandidateAndRetired = 0;
    };
    [[nodiscard]] OpaqueSceneAllocationBytes opaqueSceneAllocationBytes() const noexcept;
    // Most recently prepared frame attempt, including a later recording refusal.
    // No preparation leaves these unchanged. CPU eligibility is not GPU reuse
    // or submission/completion evidence.
    [[nodiscard]] TemporalHistoryAdmission lastTemporalHistoryAdmission() const noexcept;
    [[nodiscard]] bool lastTemporalViewPredecessorValid(std::uint32_t viewSlot = 0) const noexcept;
    struct OpaqueSceneCaptureObservation {
        OpaqueSceneCaptureMode requested = OpaqueSceneCaptureMode::HalfResolutionPyramid;
        std::optional<OpaqueSceneCaptureMode> effective;
        bool resourcesAvailable = false;
        VkExtent2D extent{};
        std::uint32_t mipLevels = 0;
        std::uint64_t targetGeneration = 0;
        OpaqueDepthEncoding depthEncoding = OpaqueDepthEncoding::Scalar;
    };
    [[nodiscard]] OpaqueSceneCaptureObservation
    opaqueSceneCaptureObservation(std::uint32_t viewSlot = 0) const noexcept;

    void setLights(const pbr::LightSourceRegistry& reg);
    void setLights(std::span<const pbr::LightDescriptor> lights);
    void setEnvironment(const pbr::Atmosphere& atmosphere,
                        std::span<const pbr::LightDescriptor> lights);

    void setAutoExposureEnabled(bool enabled);
    [[nodiscard]] bool autoExposureEnabled() const noexcept;

    MaterialLibrary* materials() { return m_materialLibrary.get(); }
    // Owner thread, outside frame recording. Known unsafe or unavailable state
    // rejects creation before native preparation or slot-reuse waits. Accepted
    // work may remain in flight; recycling an unreferenced slot still waits idle.
    std::shared_ptr<DigitalPanel> createDigitalPanel(const DigitalPanelDescription&, const scene::TexturePayload&);
    [[nodiscard]] TemporalObjectId allocateTemporalObjectId();

    // Owner thread, outside frame recording. Accepted submissions may still be
    // in flight; uncertain completion state rejects publication. Rejection also
    // releases encoded scene sources through the usual adoption cleanup guard.
    scene::SceneHandle adopt(const scene::Scene& s);
    // Outside frame recording: false retains the caller's handle if the queue is
    // full or completion evidence is unsafe. True transfers ownership to Engine
    // until accepted submissions complete; it does not mean resources are freed.
    [[nodiscard]] bool tryRetireScene(scene::SceneHandle& handle);

    void addSceneContributor(scene::ISceneContributor* contributor);
    void removeSceneContributor(scene::ISceneContributor* contributor);
    const std::vector<scene::ISceneContributor*>& sceneContributors() const { return m_sceneContributors; }
    // Host-driven contributor chain (R04): snapshot active contributors into a
    // CPU scene::Scene, adopt them transactionally outside frame recording, or
    // query their merged world bounds and per-instance velocity streams.
    // Snapshot borrows the contributors registered at entry; additions take
    // effect on a later call. Removed contributors must still outlive this call.
    // Activity is checked when each contributor is visited. Contributors transfer
    // encoded-source cleanup to the target as specified by ISceneContributor.
    // On failure, encoded sources present in the partial scene are released.
    // On success, the caller owns their cleanup (for example, through adopt).
    [[nodiscard]] scene::Scene snapshotSceneContributors(
        const math::mat4& rootTransform = math::mat4(1.0f)) const;
    [[nodiscard]] scene::SceneHandle adoptSceneContributors(
        const math::mat4& rootTransform = math::mat4(1.0f));
    [[nodiscard]] std::vector<math::vec3> collectContributorInstanceVelocities() const;
    [[nodiscard]] std::optional<math::BoundingSphere> contributorBoundingSphere() const noexcept;

    // Owner-thread CPU update, normally before runFrame snapshots the matrices.
    // Empty input and scenes without joints are no-ops. Otherwise the scene must
    // belong to this Engine and retain its live palette with matching cached
    // offset/count. A shorter input updates only that palette's prefix.
    // Non-finite matrices are rejected before any palette or revision change;
    // the caller may handle the exception while retaining the last accepted pose.
    void updateSkinning(const scene::SceneHandle& h, const std::vector<math::mat4>& joints);

    vk::Context& context() { return *m_ctx; }
    [[nodiscard]] const vk::Context& context() const { return *m_ctx; }
    vk::Swapchain& swapchain() { return *m_swap; }
    [[nodiscard]] VkFormat presentationColorFormat() const noexcept;
    vk::RenderGraph& renderGraph() const { return *m_renderGraph; }

    [[nodiscard]] bool supportsTexturePayloadFormat(
        scene::TexturePayloadFormat format) const;

    using DeferredGraphPass = std::function<void(vk::RenderGraph&)>;
    void deferGraphPass(DeferredGraphPass declaration);
    // Collection callback only, Stage-3 composite opaque receiver lighting.
    // Producers must declare matching named buffer/range identities in this
    // frame's graph (e.g. via deferGraphPass). Unsupported paths return false.
    // True accepts a candidate; actual use additionally needs opaque demand
    // and a directional sun at slot zero in the frozen frame.
    [[nodiscard]] bool setWaterReceiverSurfaces(const WaterReceiverSurfaces& surfaces);
    [[nodiscard]] const WaterReceiverSurfaces& waterReceiverSurfaces() const noexcept { return m_waterReceiverSurfaces; }
    [[nodiscard]] bool retainFrameImage(std::shared_ptr<const vk::Image> image);
    [[nodiscard]] bool retainFramePayloadResources(
        std::shared_ptr<const void> owner, std::uint64_t retainedBytes);
    struct FramePayloadResourceRequest {
        std::shared_ptr<const void> owner;
        std::uint64_t retainedBytes = 0U;
    };
    static constexpr std::size_t kMaxFramePayloadResourceBatchRequests = 4096U;
    [[nodiscard]] bool retainFramePayloadResourceBatch(
        std::span<const FramePayloadResourceRequest> requests);
    [[nodiscard]] bool canRetainAdditionalFramePayloadResources(
        std::uint64_t retainedBytes) const noexcept;
    vk::FrameLoop& frameLoop() { return *m_loop; }
    std::uint32_t activeFrameIndex() const noexcept { return m_activeFrameIndex; }
    std::uint64_t activeFrameAttempt() const noexcept { return m_frameRecordingAttempt; }
    core::TaskGraph& taskGraph() { return *m_taskGraph; }
    vk::AsyncUploader& asyncUploader() { return *m_asyncUploader; }
    vk::Buffer* jointBuffer(std::uint32_t frameIndex) const { return m_jointBuffers[frameIndex].get(); }
    vk::Image* blackStubHDR() const { return m_blackStubHDR.get(); }

    // Publish completed uploads on the owner thread, outside frame recording.
    // The next recorded frame acquires the exact ranges before its consumers; accepted
    // imports retain their owners through submission completion. Known accepted
    // work may still be in flight. Capacity/byte pressure or unsafe/unavailable
    // renderer state returns false without retaining inputs; the caller keeps
    // ownership and may retry after recovery. Do not also publish these resources through
    // scene adoption's transfer-acquire path. Consumers retain their own owners
    // for later use and must use the imported sampled-image layout consistently.
    [[nodiscard]] bool enqueueGraphicsImports(
        std::span<const GraphicsImageImport> images,
        std::span<const GraphicsBufferImport> buffers);

    std::optional<math::vec2> projectToScreen(const math::vec3& worldPos) const noexcept;

    void setFont(std::span<const std::byte> ttfBytes,
                 float pixelHeight = 32.0f,
                 std::uint32_t atlasSize = 512);
    void setFontFromFile(const char* path,
                         float pixelHeight = 32.0f,
                         std::uint32_t atlasSize = 512);
    bool  hasFont()         const noexcept;
    float textLineHeight()  const noexcept;
    float textAscent()      const noexcept;
    float textWidth(std::string_view s) const noexcept;
    std::optional<vk::TextHorizontalBounds> textHorizontalBounds(std::string_view s) const noexcept;

    // Scalar post overrides apply to this entire family without changing the
    // configured baseline or construction-owned effects/recipes. Settings and
    // raster sampling are frozen before cb. PostProcessFrameIntent defaults to
    // unjittered sampling; explicit Jittered requires TAA and supported temporal
    // content. A declaration/content mismatch rejects recording before submit.
    vk::FrameOutcome runFrame(const Camera& cam,
                              const std::function<void(Drawable&)>& cb,
                              const PostProcessFrameIntent& postIntent = {},
                              const DeformationFrameIntent& deformationIntent = {});

    vk::FrameOutcome runStereoFrame(const Camera& leftCam, const Camera& rightCam,
                                    const std::function<void(Drawable&)>& cb,
                                    const PostProcessFrameIntent& postIntent = {},
                                    const DeformationFrameIntent& deformationIntent = {});

    void waitIdle();
    [[nodiscard]] VkResult waitIdleChecked() const noexcept;

    using FrameRenderPlan = mgfx::FrameRenderPlan;

    [[nodiscard]] pbr::Atmosphere updateSnapshots(const vk::FrameContext& fc);
    void checkRenderTargets();
    FrameRenderPlan buildFrameRenderPlan(const FrameDrawIndex& drawIndex) const;

private:
    void prepareTemporalRigidFrame(std::uint32_t frameIndex,
                                   std::span<Drawable::Item> items, FrameRenderPlan& plan);
    [[nodiscard]] std::optional<vk::FrameOutcome> preparePresentationGeneration();
    [[nodiscard]] vk::FrameOutcome runFrameFamily(
        const Camera& leftCam, const Camera& rightCam, bool stereoRequested,
        const std::function<void(Drawable&)>& cb,
        const PostProcessFrameIntent& postIntent = {},
        const DeformationFrameIntent& deformationIntent = {});

    void initLayoutsAndPipeline();
    void ensurePlanarReflectionPass(VkDescriptorSetLayout viewLayout);
    void preparePlanarReflectionView(const vk::FrameContext& frame,
                                    FrameViewContext& view, const FrameRenderPlan& plan);
    void initWhiteAlbedo();
    void initBlackStubHDR();
    void validateRenderSchema() const;

    std::shared_ptr<CacheUploadCounters> m_cacheUploadCounters = std::make_shared<CacheUploadCounters>();
    ProceduralPayload m_proceduralPayload{};
    EnvironmentVolumePayload m_environmentVolumePayload{};

    std::vector<std::unique_ptr<vk::Buffer>> m_jointBuffers;
    std::vector<std::uint64_t>               m_cachedJointRevisions;
    std::shared_ptr<scene::JointMatrixArena> m_jointArena;

    struct PendingTemporalRigidFrame {
        std::vector<TemporalRigidPose> poses;
        bool coherent = true;
    };
    // The accepted ledger is reserved only after a motion consumer is admitted.
    TemporalRigidHistory m_temporalRigidHistory{0U};
    std::vector<PendingTemporalRigidFrame> m_pendingTemporalRigidFrames;
    std::vector<std::unique_ptr<vk::Buffer>> m_temporalRigidBuffers;
    bool m_temporalInstancesEnabled = false;
    std::uint64_t m_nextTemporalObjectId = 1U;

    void validatePostInit();
    void validateRuntimeOwnership() const;
    bool refractionRuntimeResourcesAvailable() const;
    void prepareOpaqueSceneCapture();
    void initSharedBuffers();
    void initPerFrame();
    void initInstanceArenas();
    bool normalGBufferRequired() const;

    void emitTextGlyphs(std::string_view  text,
                        math::vec2        anchorPx,
                        float             pxSize,
                        const math::vec4& color);
    pbr::AtmosphereBlock packAtmosphere(const pbr::Atmosphere& a);

    Config                            m_cfg;
    std::optional<pbr::ShaderContractReport> m_shaderContractReport;
    PostProcessConfig                 m_runtimePostProcess{};
    PresentationAttachmentPlan        m_presentationAttachmentPlan{};
    PresentationPathPlan              m_presentationPathPlan{};
    PresentationPathSupport           m_presentationPathSupport{};
    ShadowOwnershipPlan               m_shadowOwnershipPlan{};
    EnvironmentIblPlan                m_environmentIblPlan{};
    vk::Context*                      m_ctx = nullptr;
    vk::Swapchain*                    m_swap = nullptr;
    vk::FrameLoop*                    m_loop = nullptr;
    std::uint64_t                     m_gpuTimingRendererId = 0;
    std::unique_ptr<vk::Image>        m_whiteAlbedo;
    std::unique_ptr<vk::Image>        m_blackStubHDR;

    pbr::Atmosphere                   m_currentAtmosphere{};
    pbr::Weather                      m_currentWeather{};
    pbr::LightSourceRegistry          m_currentLights{};
    std::vector<pbr::LightDescriptor> m_lightRegistryScratch;
    std::size_t                       m_lightInputSpan = 0;
    std::uint64_t                     m_lightsRevision = 1;
    std::uint64_t                     m_packedLightsRevision = 0;
    std::uint32_t                     m_cachedLightSpan = 0;
    std::unique_ptr<pbr::LightsBlock> m_lightSnapshot =
        std::make_unique<pbr::LightsBlock>();

    struct MaterialSetLayoutOwner {
        VkDevice device = VK_NULL_HANDLE;
        VkDescriptorSetLayout handle = VK_NULL_HANDLE;
        ~MaterialSetLayoutOwner();
        MaterialSetLayoutOwner() = default;
        MaterialSetLayoutOwner(const MaterialSetLayoutOwner&) = delete;
        MaterialSetLayoutOwner& operator=(const MaterialSetLayoutOwner&) = delete;
        MaterialSetLayoutOwner& operator=(VkDescriptorSetLayout h) noexcept {
            handle = h;
            return *this;
        }
        operator VkDescriptorSetLayout() const noexcept { return handle; }
    } m_materialSetLayout;

    std::unique_ptr<IBLPass>          m_iblPass;
    VkDescriptorSetLayout             m_digitalPanelSetLayout = VK_NULL_HANDLE;
    std::array<std::shared_ptr<DigitalPanel>, 8> m_digitalPanels;
    std::unique_ptr<vk::DescriptorAllocator> m_descAlloc;
    std::unique_ptr<MeshPass>         m_meshPass;
    SubmissionRetirementQueue<std::shared_ptr<const void>> m_retiredMeshLiteralFamilies;
    MeshRecipeReport                  m_meshRecipeReport{};

    std::vector<std::unique_ptr<vk::Buffer>> m_backgroundAtmosBuffers;
    std::vector<pbr::AtmosphereBlock>        m_cachedBackgroundAtmosBlocks;
    std::vector<bool>                        m_backgroundAtmosBufferValid;
    std::vector<std::unique_ptr<vk::Buffer>> m_atmosBuffers;
    std::vector<pbr::AtmosphereBlock>        m_cachedAtmosBlocks;
    std::vector<bool>                        m_atmosBufferValid;
    std::vector<std::unique_ptr<vk::Buffer>> m_lightsBuffers;
    std::vector<pbr::LightsBlock>            m_cachedLightBlocks;
    std::vector<VkDeviceSize>                m_cachedLightUploadBytes;
    std::vector<std::uint64_t>               m_cachedLightSlotRevisions;

    struct UploadedFrameSnapshotCache {
        bool atmosValid = false;
        pbr::AtmosphereBlock atmos{};
        bool backgroundAtmosValid = false;
        pbr::AtmosphereBlock backgroundAtmos{};
        std::uint32_t uploadedLightSlots = 0;
        std::array<std::uint32_t, pbr::kMaxShadowedLights> shadowAtlasSourceSlots{};
    };
    std::vector<UploadedFrameSnapshotCache>  m_uploadedSnapshots;
    std::uint64_t                            m_lightsGeneration = 1U;
    std::vector<std::uint64_t>               m_uploadedLightsGenerations;

    math::vec3                        m_firstDirToSun  = math::vec3(0.0f, 1.0f, 0.0f);
    math::vec3                        m_firstDirColor  = math::vec3(0.0f);
    math::vec3                        m_secondDirToLight = math::vec3(0.0f, 1.0f, 0.0f);
    math::vec3                        m_secondDirColor   = math::vec3(0.0f);
    bool                              m_hasSecondDir     = false;

    std::unique_ptr<core::TaskGraph>    m_taskGraph;
    std::unique_ptr<vk::AsyncUploader>  m_asyncUploader;
    std::unique_ptr<DrawQueue>          m_drawQueue;
    std::unique_ptr<MaterialLibrary>    m_materialLibrary;

    struct FrameImageLeases {
        std::vector<std::shared_ptr<const vk::Image>> owners;
        std::uint64_t bytes = 0;
        std::uint64_t submissionSerial = 0;
    };
    std::vector<FrameImageLeases> m_frameImageLeases;
    struct FramePayloadLeases {
        struct Lease {
            std::shared_ptr<const void> owner;
            std::uint64_t bytes = 0;
        };
        std::vector<Lease> owners;
        std::uint64_t bytes = 0;
        std::uint64_t submissionSerial = 0;
    };
    std::vector<FramePayloadLeases> m_framePayloadLeases;
    void collectCompletedFrameLeases(std::uint64_t completedSubmission) noexcept;
    void collectCompletedFrameResources(std::uint64_t completedSubmission);
    std::uint32_t m_frameImageRecordingSlot = ~0U;
    std::uint64_t m_frameRecordingAttempt = 0;

    std::unique_ptr<GraphicsImportQueue> m_graphicsImports;
    SubmissionRetirementQueue<scene::SceneHandle> m_retiredScenes;
    void collectRetiredSceneResources(std::uint64_t completedSubmission) noexcept;

    std::unordered_map<std::string, std::weak_ptr<vk::Image>> m_sceneTextureCache;
    TransferAcquireQueue m_transferAcquires;

    // Owns accepted surface and target identity together; Engine keeps no
    // independently mutable copy of the committed presentation surface.
    SceneTargetLifecycle m_sceneTargets{};
    std::uint64_t m_opaqueSceneLiveBytes = 0;
    std::uint64_t m_opaqueScenePeakBytes = 0;

    VkExtent2D m_sceneExtent = {0, 0};
    RenderTargetRebuildState m_renderTargetRebuildState;
    std::unique_ptr<PostProcessPipeline> m_postPipeline;
    std::unique_ptr<DirectForwardTargets> m_directTargets;
    std::unique_ptr<FrameOrchestrator> m_orchestrator;
    std::unique_ptr<ViewOrchestrator> m_viewOrchestrator;
    std::unique_ptr<PlanarReflectionPass> m_planarReflectionPass;
    std::optional<float> m_planarReflectionPlane;
    std::optional<FrameShadowCasterBounds> m_directionalShadowCasterBounds;
    float m_planarReflectionScale = 0.25f;
    PostProcessPipeline* postPipeline() const { return m_postPipeline.get(); }

    std::unique_ptr<TextPass>        m_ownedTextPass;
    std::unique_ptr<ShadowPass>      m_shadowPass;
    ShadowPass* shadowPass() { return m_shadowPass.get(); }
    const ShadowPass* shadowPass() const { return m_shadowPass.get(); }

    const Drawable* m_collectingDrawable = nullptr;

    std::unique_ptr<ScenePass>           m_scenePass;
    ScenePass* scenePass() const { return m_scenePass.get(); }
    std::vector<scene::ISceneContributor*> m_sceneContributors;

    std::unique_ptr<vk::RenderGraph>     m_renderGraph;
    std::vector<DeferredGraphPass>       m_deferredGraphPasses;
    WaterReceiverSurfaces                m_waterReceiverSurfaces{};

    TextPass* m_textPass = nullptr;
    TextPass* textPass() { return m_textPass; }
    [[nodiscard]] VkExtent2D currentExtent() const noexcept {
        return m_loop ? m_loop->presentationSurfaceState().extent
                      : (m_swap ? m_swap->extent() : VkExtent2D{0, 0});
    }

    VkExtent2D                        m_currentFbExtent = {0, 0};
    std::uint32_t                     m_activeFrameIndex = 0U;
    std::uint64_t                     m_lastAcceptedRenderSequence = 0U;
    std::uint64_t                     m_pendingRenderSequence = 0U;
    void settleTemporalFrame(std::uint32_t frameSlot, bool accepted) noexcept;

    std::vector<Drawable::Item>       m_frameDrawItems;
    FrameDrawIndex                    m_frameDrawIndex;
    std::vector<Drawable::Item>       m_lastDrawableItems;
    TemporalHistoryAdmission          m_lastTemporalHistoryAdmission;
    std::array<bool, PresentationResourceKey::kMaxViews> m_lastTemporalViewPredecessorValid{};
    RenderFrameSubmissionObservation  m_lastRenderSubmissionObservation{};

    enum class SceneProbePhase { Idle, Queued, Prepared, Recorded, Submitted };
    struct PendingSceneColorProbe {
        SceneProbePhase phase = SceneProbePhase::Idle;
        SceneColorProbeResult result{};
        std::shared_ptr<vk::Buffer> buffer;
    } m_sceneColorProbe;
    std::optional<SceneColorProbeResult> m_sceneColorProbeResult;
    void finishSceneColorProbe(SceneColorProbeStatus status) noexcept;
    void collectSceneColorProbe(std::uint64_t completedSerial) noexcept;
    void settleSceneColorProbeAttempt(std::uint64_t submittedBefore) noexcept;
    void registerSceneColorProbePasses(vk::RenderGraph& graph, std::uint32_t hdrResource,
        VkImage image, VkExtent2D extent, VkFormat format, std::uint64_t targetGeneration);

    float                             m_elapsedTime = 0.0f;

    math::mat4 m_primaryViewProjection{1.0f};
    VkExtent2D m_primaryViewExtent{0, 0};
    VkOffset2D m_primaryViewOffset{0, 0};
    bool m_primaryProjectionValid = false;

    struct TemporalRigidIndexEntry {
        TemporalObjectId object{};
        std::uint32_t poseIndex = 0U;
        std::uint32_t epoch = 0U;
        bool instanced = false;
    };
    void resetTemporalRigidIndex() noexcept;
    [[nodiscard]] TemporalRigidIndexEntry* findTemporalRigidIndexSlot(TemporalObjectId object) noexcept;
    std::vector<TemporalRigidIndexEntry> m_temporalRigidIndex;
    std::uint32_t m_temporalRigidIndexEpoch = 0U;
    std::vector<std::uint8_t> m_temporalRigidPredecessorValid;

};

}  // namespace mgfx
