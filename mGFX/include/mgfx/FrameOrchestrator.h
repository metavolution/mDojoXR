#pragma once

#include "mgfx/Drawable.h"
#include "mgfx/EnvironmentIblPolicy.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/TransferAcquireQueue.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameLoop.h"
#include <string>
#include <span>
#include <vector>

namespace mgfx {
namespace vk {
class RenderGraph;
class XRSwapchain;
} // namespace vk

class IBLPass;
class MaterialLibrary;
class MeshPass;
class PlanarReflectionPass;
class ScenePass;
class PostProcessPipeline;
class ShadowPass;
class TextPass;
class ViewOrchestrator;
namespace vk { class Context; }

// Decouples the per-frame view orchestration and RenderGraph pass
// registration from the core Engine lifecycle manager.
class FrameOrchestrator {
public:
    using ViewNames = FrameViewNames;
    using ViewResources = FrameViewResources;
    using SceneColorObservation = FrameSceneColorObservation;
    using FogVolumeObservation = FrameFogVolumeObservation;
    using ViewContext = FrameViewContext;

    struct Dependencies {
        vk::Context* context = nullptr;
        vk::RenderGraph* graph = nullptr;
        TransferAcquireQueue* transferAcquires = nullptr;
        vk::FrameLoop* frameLoop = nullptr;
        IBLPass* iblPass = nullptr;
        const EnvironmentIblPlan* environmentIblPlan = nullptr;
        ShadowPass* shadowPass = nullptr;
        MeshPass* meshPass = nullptr;
        MaterialLibrary* materials = nullptr;
        ScenePass* scenePass = nullptr;
        PostProcessPipeline* postPipeline = nullptr;
        TextPass* textPass = nullptr;
        ViewOrchestrator* viewOrchestrator = nullptr;
        PlanarReflectionPass* planarReflectionPass = nullptr;
        // Copied accepted graph for this whole scheduler lifetime. Composite
        // owns post processing; direct must not retain a composite owner.
        PresentationPath presentationPath = PresentationPath::HdrComposite;
        // Optional cold observation declaration, after scene composition and
        // before view post-processing. Borrowed context lives with the scheduler.
        void* sceneObservationContext = nullptr;
        void (*declareSceneObservation)(void*, vk::RenderGraph&,
                                        const FrameViewContext&) = nullptr;
    };

    explicit FrameOrchestrator(Dependencies dependencies);
    ~FrameOrchestrator() = default;

    // Declaration borrows frame inputs, including this resolved atmosphere.
    // Engine keeps them alive through the graph's one synchronous execution.
    void recordGlobalPasses(const vk::FrameContext& fc, const pbr::Atmosphere& activeAtmosphere);
    void recordGlobalPasses(const vk::FrameContext&, const pbr::Atmosphere&&) = delete;

    // Frame-global shadow declaration. The Engine invokes this once per valid
    // renderer frame, before any eye/view pass is registered.
    void recordShadowPasses(const vk::FrameContext& fc, const FrameRenderPlan& plan,
                            VkDescriptorSet viewSet,
                            std::span<const Drawable::Item> drawItems,
                            const FrameDrawIndex& drawIndex);

    // Offscreen scene/post producers only; presentation consumers follow once
    // the complete family has been acquired and declared.
    [[nodiscard]] FogVolumeObservation recordEyePasses(const vk::FrameContext& fc,
                         const FrameViewContext& view,
                         const FrameRenderPlan& plan,
                         std::span<const Drawable::Item> drawItems,
                         const FrameDrawIndex& drawIndex);

    void recordPresentationPasses(const vk::FrameContext& fc,
                                  std::span<const FrameViewContext> views,
                                  const FrameRenderPlan& plan);

    // Complete direct family, including one final transition per native output.
    // Only a direct scheduler can call this alternative; composite entry points
    // reject direct schedulers before graph mutation. Engine must supply the
    // complete matching target/pipeline generation before using this recorder.
    void recordDirectFamily(const vk::FrameContext& fc,
                            std::span<const FrameViewContext> views,
                            const FrameRenderPlan& plan,
                            std::span<const Drawable::Item> items,
                            const FrameDrawIndex& drawIndex,
                            std::uint32_t* guideRecordedViewMask = nullptr);

    // Names express resource ownership, not output API.  SBS and OpenXR both
    // need distinct left/right graph resources; only true mono uses no prefix.
    // Stereo-array OpenXR swapchains share one physical target image across
    // per-layer eye views when composite presentation records both eyes.
    const FrameViewNames& getViewNames(
        uint32_t viewSlot, uint32_t viewCount, bool useXR = false, bool sharedTarget = false) const;

private:
    void recordFinalTransitions(std::span<const FrameViewContext> views);
    Dependencies m_dependencies;
    vk::RenderGraph* m_graph = nullptr;
    
    FrameViewNameSet m_viewNames;

    static void resolveTransferAcquires(void* context, std::uint64_t frameSlot,
                                        bool submitted) noexcept;
    struct TransferFrameStorage {
        std::vector<ImageAcquire> images;
        std::vector<BufferAcquire> buffers;
        bool quarantined = false;
    };
    // FrameLoop retires the selected slot before declaration. Successful submit
    // keeps these strong owners until that fence, not merely until the next CPU
    // frame. Known-unsubmitted commands return their complete lease to the queue.
    // An uncertain native submission quarantines its owners and outstanding
    // queue lease until checked teardown or the device-lost destruction path.
    std::vector<TransferFrameStorage> m_transferFrames;
    std::vector<VkImageMemoryBarrier2> m_imageAcquireBarriers;
    std::vector<VkBufferMemoryBarrier2> m_bufferAcquireBarriers;
};

} // namespace mgfx
