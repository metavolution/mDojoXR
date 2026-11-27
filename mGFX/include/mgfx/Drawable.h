#pragma once

#include <optional>
#include <functional>
#include <span>
#include <string_view>
#include <vector>
#include <cstdint>
#include <memory>
#include <vulkan/vulkan.h>

#include "mgfx/math/Types.h"
#include "mgfx/pbr/Material.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/DrawQueue.h"
#include "mgfx/DrawSelection.h"
#include "mgfx/RenderBufferView.h"
#include "mgfx/FrameViews.h"

namespace mgfx {

class Engine;
class TextPass;

class Drawable {
public:
    // The exact binary32 monotonic time supplied to this frame's view uniforms.
    [[nodiscard]] float presentationTimeSeconds() const noexcept { return m_presentationTimeSeconds; }
    // The renderer's original binary64 clock for CPU phase reduction.
    [[nodiscard]] double precisePresentationTimeSeconds() const noexcept { return m_precisePresentationTimeSeconds; }
    // Caller evaluates its semantic clock once; this packet is shared by every
    // view. FrameLoop has retired the active storage slot before this callback.
    void updateDigitalPanel(DigitalPanel& panel,std::span<const DigitalPanelCell> cells,
                            double logicalSeconds,float scanPhase,float pulse) {
        m_dq->updateDigitalPanel(panel,cells,logicalSeconds,scanPhase,pulse);
    }

    // Atomically publish a group of externally backed stream draw items. GPU
    // preparations, leases, and submission callbacks remain intact on failure;
    // only the draw-list suffix is removed. The callback must use stream draws
    // and must not publish unrelated output or alter the draw queue itself.
    [[nodiscard]] bool tryAtomicExternalStreams(const std::function<bool()>& record);
    // Atomically append owning mesh and externally backed stream draw items.
    // Resource preparations and callbacks remain retained on rollback; the
    // callback must not publish unrelated output or mutate the queue directly.
    [[nodiscard]] bool tryAtomicOwnedDraws(const std::function<bool()>& record);
    // Record a complete fallback first, then a candidate. Candidate success
    // removes only the fallback draw items; failure keeps the already-admitted
    // fallback. GPU work and resource leases for both recordings remain valid.
    [[nodiscard]] bool tryOwnedAlternatives(const std::function<bool()>& fallback,
        const std::function<bool()>& candidate,bool& candidateSelected);
    // True while a draw transaction can still discard recorded draw items.
    [[nodiscard]] bool drawTransactionActive() const noexcept { return m_drawSelectionScope != nullptr; }
    // Capture enclosing recording selection for a deferred semantic commit.
    // Still requires submission acceptance. Never gates native cleanup/leases.
    [[nodiscard]] DrawSelection drawSelection();
    // Recording-only admission of an immutable owning Mesh and both buffers.
    // The existing frame-slot lease keeps CPU draw pointers and native bindings
    // alive through completion. False adds no mesh lease and emits no geometry.
    [[nodiscard]] bool prepareMesh(std::shared_ptr<const vk::Mesh> mesh);

    // Prepare every part of a composite selection before emitting any draws.
    // Partial lease admission may retain extra owners, but emits no geometry.
    [[nodiscard]] bool prepareStream(const RenderBufferView& view,
                                    std::shared_ptr<const vk::Mesh> mesh = {});

    // All material-bearing tryDraw* calls require a live material slot before
    // resource preparation. Material rejection adds no leases, reads or draw items.
    // Later release preserves already-recorded draws through existing snapshots/
    // retirement. Liveness cannot distinguish owners of a recycled numeric handle.
    [[nodiscard]] bool tryDrawMesh(
        std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
        const math::mat4& model,
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        bool hasSkinning = false, const math::vec4& extraData = math::vec4(0.0f),
        TemporalObjectId temporalObject = {});

    // Checked retained-mesh admission into the translucent draw queue.
    [[nodiscard]] bool tryDrawTranslucentMesh(
        std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
        const math::mat4& model,
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        bool hasSkinning = false, const math::vec4& extraData = math::vec4(0.0f),
        TemporalObjectId temporalObject = {});

    [[nodiscard]] bool tryDrawInstanceStream(
        std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
        const RenderBufferView& instances, std::uint32_t firstInstance,
        std::uint32_t instanceCount,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        const math::vec4& extraData = math::vec4(0.0f), std::uint8_t viewMask=kDrawViewAll);

    // CPU-authored, opaque, canonical one-chunk instances. Each nonzero ID
    // comes from Engine::allocateTemporalObjectId and is never reassigned to a
    // different logical object. The caller changes its separate revision on
    // topology, LOD, material, tint or instance-attribute discontinuities.
    // IDs and world models are copied during this call. The caller attests an
    // opaque material (the library does not retain the Opaque/Blend distinction).
    [[nodiscard]] bool tryDrawTemporalInstances(
        const std::shared_ptr<const vk::Mesh>& mesh, MaterialHandle material,
        std::span<const vk::InstanceData> instances, std::span<const TemporalObjectId> identities,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& tint = math::vec4(1.0f), bool doubleSided = false);

    [[nodiscard]] bool tryDrawVertexStream(
        std::shared_ptr<const vk::Mesh> topology, MaterialHandle material,
        const RenderBufferView& vertices,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        const math::vec4& extraData = math::vec4(0.0f));

    // The producer must bound GPU-authored counts to the supplied vertex view.
    // Admission validates the command storage/ABI, without reading it back.
    // Both indirect paths preflight both views before retention/read declarations.
    // Later resource-budget refusal may retain partial preparation, never a draw.
    [[nodiscard]] bool tryDrawVertexIndirect(
        MaterialHandle material, const RenderBufferView& vertices,
        const RenderBufferView& command, const math::BoundingSphere& bounds,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        const math::vec4& extraData = math::vec4(0.0f));

    [[nodiscard]] bool tryDrawTranslucentVertexStream(
        std::shared_ptr<const vk::Mesh> topology, MaterialHandle material,
        const RenderBufferView& vertices,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        const math::vec4& extraData = math::vec4(0.0f));

    // Same early view preflight and partial-preparation rules as the opaque path.
    [[nodiscard]] bool tryDrawTranslucentVertexIndirect(
        MaterialHandle material, const RenderBufferView& vertices,
        const RenderBufferView& command, const math::BoundingSphere& bounds,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        const math::vec4& extraData = math::vec4(0.0f));

    // Canonical mesh vertices with full or compact instance streams. The borrowed
    // overload leaves mesh lifetime with the caller; the owning overload retains
    // it for frame completion. Layout/range/view and indirect recording-capacity
    // rejection precede retention; oversized requests return false as a whole.
    // Resource-budget failure may retain partial preparations, never a draw item.
    [[nodiscard]] bool tryDrawIndexedIndirect(
        const vk::Mesh& mesh, MaterialHandle material,
        const RenderBufferView& instances, std::uint32_t firstInstance,
        std::uint32_t instanceCapacity,
        const RenderBufferView& commands, std::uint32_t firstCommand,
        std::uint32_t drawCount = 1U,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        const math::vec4& extraData = math::vec4(0.0f));

    [[nodiscard]] bool tryDrawIndexedIndirect(
        std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
        const RenderBufferView& instances, std::uint32_t firstInstance,
        std::uint32_t instanceCapacity,
        const RenderBufferView& commands, std::uint32_t firstCommand,
        std::uint32_t drawCount = 1U,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        pbr::RenderMode renderMode = pbr::RenderMode::Full,
        std::uint32_t featureFlags = 0U, bool doubleSided = false,
        const math::vec4& extraData = math::vec4(0.0f));

    void drawStaticScene(scene::StaticSceneDrawCache& cache,
                         const math::mat4& placement = math::mat4(1.0f),
                         const math::vec4& baseColorTint = math::vec4(1.0f),
                         float emissiveScale = 1.0f);

    void draw(const vk::Mesh& mesh,
              MaterialHandle material,
              const math::mat4& model,
              const math::vec4& baseColorTint = math::vec4(1.0f),
              const DrawOptions& options = {});

    void draw(const vk::Mesh& mesh,
              MaterialHandle  material,
              const math::mat4& model,
              const math::vec4& baseColorTint,
              pbr::RenderMode   renderMode,
              std::uint32_t     featureFlags  = 0,
              bool              doubleSided   = false,
              bool              hasSkinning   = false,
              const math::vec4& extraData     = math::vec4(0.0f),
              TemporalObjectId temporalObject = {});

    // Persistent single-instance rigid object. The explicit temporal identity
    // opts this draw into accepted rigid-transform history; it does not infer
    // identity from a mesh/material address. Deforming/skinned content should
    // keep using draw()/the specialized routes until it owns a richer contract.
    void drawRigid(const vk::Mesh& mesh,
                   MaterialHandle material,
                   const math::mat4& model,
                   TemporalObjectId temporalObject,
                   const math::vec4& baseColorTint = math::vec4(1.0f),
                   pbr::RenderMode renderMode = pbr::RenderMode::Full,
                   std::uint32_t featureFlags = 0,
                   bool doubleSided = false,
                   const math::vec4& extraData = math::vec4(0.0f));

    void drawInstanced(const vk::Mesh& mesh,
                       MaterialHandle material,
                       std::span<const vk::InstanceData> instances,
                       const math::mat4& groupModel = math::mat4(1.0f),
                       const math::vec4& baseColorTint = math::vec4(1.0f),
                       const DrawOptions& options = {},
                       const math::BoundingSphere* precomputedBounds = nullptr);

    void drawInstanced(const vk::Mesh& mesh,
                        MaterialHandle  material,
                        std::span<const vk::InstanceData> instances,
                        const math::mat4& groupModel,
                        const math::vec4& baseColorTint,
                        pbr::RenderMode   renderMode,
                        std::uint32_t     featureFlags  = 0,
                        bool              doubleSided   = false,
                        bool              hasSkinning   = false,
                        const math::vec4& extraData = math::vec4(0.0f));

    // Complete synchronous admission of prefilled ordinary opaque groups.
    void drawOpaqueInstanceBatch(std::span<const DrawQueue::OpaqueInstanceGroup> groups);

    void drawCompactInstanced(const vk::Mesh& mesh,
                              MaterialHandle material,
                              std::span<const vk::CompactInstanceData> instances,
                              const math::mat4& groupModel = math::mat4(1.0f),
                              const math::vec4& baseColorTint = math::vec4(1.0f),
                              const DrawOptions& options = {});

    void drawCompactInstanced(const vk::Mesh& mesh,
                        MaterialHandle  material,
                        std::span<const vk::CompactInstanceData> instances,
                        const math::mat4& groupModel,
                        const math::vec4& baseColorTint,
                        pbr::RenderMode   renderMode,
                        std::uint32_t     featureFlags  = 0,
                        bool              doubleSided   = false,
                        bool              hasSkinning   = false,
                        const math::vec4& extraData = math::vec4(0.0f));

    // Native instance streams bypass the CPU instance arena and generic
    // CPU-authored culling. This is producer-independent: a compute derivative,
    // imported buffer or cached staged upload may supply the same vertex ABI.
    // These low-level overloads borrow handles. The caller must retain owners
    // through completion and declare physical buffer reads in the graph;
    // FrameSlotBufferCache provides reusable storage/retention for this purpose.
    // Native-buffer entry points borrow their backing and mesh; the producer
    // owns synchronization and lifetime through queued recording and GPU use.
    // Unbounded instance transforms carry no trusted spatial bounds. Use the
    // bounded entry point when the producer can attest an aggregate envelope.
    // Item-capacity refusal publishes no partial draw; prior stream/resource
    // preparation through other APIs can remain retained for the frame.
    void drawExternalInstanced(const vk::Mesh& mesh,
                               MaterialHandle material,
                               VkBuffer instanceBuf,
                               VkDeviceSize instanceOffset,
                               std::uint32_t instanceCount,
                               const math::mat4& groupModel = math::mat4(1.0f),
                               const math::vec4& baseColorTint = math::vec4(1.0f),
                               const DrawOptions& options = {});

    void drawExternalInstanced(const vk::Mesh& mesh,
                               MaterialHandle material,
                               VkBuffer instanceBuf,
                               VkDeviceSize instanceOffset,
                               std::uint32_t instanceCount,
                               const math::mat4& groupModel,
                               const math::vec4& baseColorTint,
                               pbr::RenderMode renderMode,
                               std::uint32_t featureFlags = 0,
                               bool doubleSided = false,
                               bool hasSkinning = false,
                               const math::vec4& extraData = math::vec4(0.0f));

    // Bounds enclose resident instances before groupModel. A nonempty chunk
    // span supplies one such envelope per chunk and requires a complete
    // triangle-list partition; empty keeps the aggregate whole-mesh draw.
    void drawExternalInstancedBounded(
        const vk::Mesh& mesh,
        MaterialHandle material,
        VkBuffer instanceBuf,
        VkDeviceSize instanceOffset,
        std::uint32_t instanceCount,
        const math::BoundingSphere& bounds,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        const DrawOptions& options = {},
        std::uint32_t firstInstance = 0,
        std::span<const math::BoundingSphere> chunkBounds = {},
        bool affine64Instances = false);

    // One isolated timed draw. The queue composes the host transform with the
    // content-space offset and records that same resolved transform for capture.
    void drawExternalInstancedTranslated(
        const vk::Mesh& mesh, MaterialHandle material,
        VkBuffer instanceBuf, VkDeviceSize instanceOffset,
        const math::BoundingSphere& restBounds, math::vec2 offset,
        float maxOffsetMetres, const math::mat4& worldFromContent,
        const math::vec4& baseColorTint, const DrawOptions& options,
        std::uint32_t firstInstance = 0);

    // Radial content-space XY scaling with an execution-bound scale receipt.
    void drawExternalInstancedRadial(
        const vk::Mesh& mesh, MaterialHandle material,
        VkBuffer instanceBuf, VkDeviceSize instanceOffset,
        const math::BoundingSphere& restBounds, math::vec2 center,
        float factor, float minScale, float maxScale, const math::mat4& worldFromContent,
        const math::vec4& baseColorTint, const DrawOptions& options,
        std::uint32_t firstInstance = 0);

    void drawExternalCompactInstanced(const vk::Mesh& mesh,
                                      MaterialHandle material,
                                      VkBuffer instanceBuf,
                                      VkDeviceSize instanceOffset,
                                      std::uint32_t instanceCount,
                                      const math::mat4& groupModel = math::mat4(1.0f),
                                      const math::vec4& baseColorTint = math::vec4(1.0f),
                                      const DrawOptions& options = {});

    void drawExternalCompactInstanced(const vk::Mesh& mesh,
                               MaterialHandle material,
                               VkBuffer instanceBuf,
                               VkDeviceSize instanceOffset,
                               std::uint32_t instanceCount,
                               const math::mat4& groupModel,
                               const math::vec4& baseColorTint,
                               pbr::RenderMode renderMode,
                               std::uint32_t featureFlags = 0U,
                               bool doubleSided = false,
                               bool hasSkinning = false,
                               const math::vec4& extraData = math::vec4(0.0f));

    void drawExternalVertexStream(const vk::Mesh& topologyMesh,
                                  MaterialHandle material,
                                  VkBuffer vertexBuf,
                                  VkDeviceSize vertexOffset = 0U,
                                  const math::mat4& groupModel = math::mat4(1.0f),
                                  const math::vec4& baseColorTint = math::vec4(1.0f),
                                  pbr::RenderMode renderMode = pbr::RenderMode::Full,
                                  std::uint32_t featureFlags = 0U,
                                  bool doubleSided = false,
                                  const math::vec4& extraData = math::vec4(0.0f));

    void drawExternalVertexIndirect(MaterialHandle material,
                                    VkBuffer vertexBuf,
                                    VkDeviceSize vertexOffset,
                                    VkBuffer indirectBuf,
                                    VkDeviceSize indirectOffset,
                                    const math::BoundingSphere& bounds,
                                    const math::mat4& groupModel = math::mat4(1.0f),
                                    const math::vec4& baseColorTint = math::vec4(1.0f),
                                    pbr::RenderMode renderMode = pbr::RenderMode::Full,
                                    std::uint32_t featureFlags = 0U,
                                    bool doubleSided = false,
                                    const math::vec4& extraData = math::vec4(0.0f));

    // Both indexed-indirect overloads skip unsupported geometry, null buffers
    // and unrecordable command intervals, then admit one complete queue item.
    // GPU-authored instances have unknown spatial bounds. The producer keeps
    // the borrowed mesh and both buffers alive through recording and GPU use,
    // synchronizes the buffers and owns command contents/backing sizes;
    // the queue only checks the host-described command interval and capacity.
    void drawExternalIndexedIndirect(const vk::Mesh& mesh,
                                     MaterialHandle material,
                                     VkBuffer indirectBuf,
                                     VkDeviceSize indirectOffset,
                                     std::uint32_t drawCount,
                                     std::uint32_t stride,
                                     VkBuffer instanceBuf,
                                     VkDeviceSize instanceOffset,
                                     const math::mat4& groupModel = math::mat4(1.0f),
                                     const math::vec4& baseColorTint = math::vec4(1.0f),
                                     const DrawOptions& options = {});

    // Raw flags preserve the compact/full layout and contextual payload lanes.
    void drawExternalIndexedIndirect(const vk::Mesh& mesh,
                               MaterialHandle material,
                               VkBuffer indirectBuf,
                               VkDeviceSize indirectOffset,
                               std::uint32_t drawCount,
                               std::uint32_t stride,
                               VkBuffer instanceBuf,
                               VkDeviceSize instanceOffset,
                               const math::mat4& groupModel,
                               const math::vec4& baseColorTint,
                               pbr::RenderMode renderMode,
                               std::uint32_t featureFlags = 0U,
                               bool doubleSided = false,
                               bool hasSkinning = false,
                               const math::vec4& extraData = math::vec4(0.0f),
                               bool isCompact = false);

    // Mapped full/compact spans (including translucent full spans) borrow the current
    // collection's arena. Fill every record before the collection callback
    // returns; do not retain or write through the span afterwards.
    // Supplied bounds assert coverage of all records and active deformation in
    // groupModel-local space, including the unscaled world-space wind allowance.
    // Omitted bounds are untrusted: playback stays direct, without a spatial
    // ordering guarantee. Supply bounds for meaningful translucent depth order.
    // Nonzero full mapped calls reject skinning; compact skinning retains
    // per-instance palette offsets and bypasses rest-bound culling.
    std::span<vk::InstanceData> drawInstancedDirect(
        const vk::Mesh& mesh,
        MaterialHandle material,
        std::size_t instanceCount,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        const DrawOptions& options = {},
        const math::BoundingSphere* precomputedBounds = nullptr);

    std::span<vk::InstanceData> drawInstancedDirect(
                        const vk::Mesh& mesh,
                        MaterialHandle  material,
                        std::size_t       instanceCount,
                        const math::mat4& groupModel,
                        const math::vec4& baseColorTint,
                        pbr::RenderMode   renderMode,
                        std::uint32_t     featureFlags  = 0,
                        bool              doubleSided   = false,
                        bool              hasSkinning   = false,
                        const math::vec4& extraData = math::vec4(0.0f),
                        std::optional<math::BoundingSphere> groupBounds = std::nullopt);

    std::span<vk::CompactInstanceData> drawCompactInstancedDirect(
        const vk::Mesh& mesh,
        MaterialHandle material,
        std::size_t instanceCount,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        const DrawOptions& options = {},
        const math::BoundingSphere* precomputedBounds = nullptr);

    void drawTranslucent(const vk::Mesh& mesh,
                         MaterialHandle material,
                         const math::mat4& model,
                         const math::vec4& baseColorTint = math::vec4(1.0f),
                         const DrawOptions& options = {});

    void drawTranslucent(const vk::Mesh& mesh,
                          MaterialHandle  material,
                          const math::mat4& model,
                          const math::vec4& baseColorTint,
                          pbr::RenderMode   renderMode,
                          std::uint32_t     featureFlags  = 0,
                          bool              doubleSided   = false,
                          bool              hasSkinning   = false,
                          const math::vec4& extraData = math::vec4(0.0f),
                          TemporalObjectId temporalObject = {});

    void drawTranslucentRigid(const vk::Mesh& mesh,
                              MaterialHandle material,
                              const math::mat4& model,
                              TemporalObjectId temporalObject,
                              const math::vec4& baseColorTint = math::vec4(1.0f),
                              pbr::RenderMode renderMode = pbr::RenderMode::Full,
                              std::uint32_t featureFlags = 0,
                              bool doubleSided = false,
                              const math::vec4& extraData = math::vec4(0.0f));

    void drawTranslucentInstanced(const vk::Mesh& mesh,
                                  MaterialHandle material,
                                  std::span<const vk::InstanceData> instances,
                                  const math::mat4& groupModel = math::mat4(1.0f),
                                  const math::vec4& baseColorTint = math::vec4(1.0f),
                                  const DrawOptions& options = {},
                                  const math::BoundingSphere* precomputedBounds = nullptr);

    void drawTranslucentInstanced(const vk::Mesh& mesh,
                                   MaterialHandle  material,
                                   std::span<const vk::InstanceData> instances,
                                   const math::mat4& groupModel,
                                   const math::vec4& baseColorTint,
                                   pbr::RenderMode   renderMode,
                                   std::uint32_t     featureFlags  = 0,
                                   bool              doubleSided   = false,
                                   bool              hasSkinning   = false,
                                   const math::vec4& extraData = math::vec4(0.0f));

    std::span<vk::InstanceData> drawTranslucentInstancedDirect(
        const vk::Mesh& mesh,
        MaterialHandle material,
        std::size_t instanceCount,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        const DrawOptions& options = {},
        const math::BoundingSphere* precomputedBounds = nullptr);

    // Output-global desktop HUD pixels. On side-by-side desktop targets the
    // HUD spans the full output exactly once; unavailable for distinct XR targets.
    void drawText(std::string_view text,
                   math::vec2        anchorPx,
                   float             pxSize = 0.0f,
                   const math::vec4& color  = math::vec4(1.0f));

    // Output-global desktop HUD pixels, alpha blended in submission order.
    // Like drawText, this is unavailable for distinct XR targets.
    void drawOverlayRect(math::vec2 originPx, math::vec2 sizePx,
                         const math::vec4& color);

    // Chosen view's output pixels (same coordinates as projectToScreen).
    // Returns false when the slot/extent or text pass is unavailable.
    [[nodiscard]] bool drawTextForView(std::uint32_t viewSlot,
                                       std::string_view text, math::vec2 anchorPx,
                                       float pxSize = 0.0f,
                                       const math::vec4& color = math::vec4(1.0f));

    // Per-view solid alpha-blended overlay rectangle in chosen view's output
    // pixels (fuses into TextPass's single procedural-quad stream without opening
    // an additional render pass or changing bound pipeline state).
    [[nodiscard]] bool drawOverlayRectForView(std::uint32_t viewSlot,
                                              math::vec2 originPx,
                                              math::vec2 sizePx,
                                              const math::vec4& color);

private:
    [[nodiscard]] bool tryDrawIndexedIndirectImpl(
        const vk::Mesh& mesh, MaterialHandle material,
        const RenderBufferView& instances, std::uint32_t firstInstance,
        std::uint32_t instanceCapacity,
        const RenderBufferView& commands, std::uint32_t firstCommand,
        std::uint32_t drawCount,
        const math::mat4& groupModel, const math::vec4& baseColorTint,
        pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
        const math::vec4& extraData, std::shared_ptr<const vk::Mesh> meshOwner);

    friend class Engine;
    Drawable(DrawQueue& dq, TextPass* textPass, VkExtent2D framebufferExtent,
             float presentationTimeSeconds = 0.0f, double precisePresentationTimeSeconds = 0.0)
        : m_dq(&dq), m_textPass(textPass), m_framebufferExtent(framebufferExtent),
          m_presentationTimeSeconds(presentationTimeSeconds),
          m_precisePresentationTimeSeconds(precisePresentationTimeSeconds) {}

    Drawable(Engine& e, DrawQueue& dq, const FrameViews& views,
             TextPass* textPass = nullptr, VkExtent2D framebufferExtent = {0, 0},
             float presentationTimeSeconds = 0.0f, double precisePresentationTimeSeconds = 0.0)
        : m_engine(&e), m_dq(&dq), m_textPass(textPass), m_frameViews(&views),
          m_framebufferExtent(framebufferExtent),
          m_presentationTimeSeconds(presentationTimeSeconds),
          m_precisePresentationTimeSeconds(precisePresentationTimeSeconds) {}

public:
    using Item = DrawQueue::Item;

public:
    Engine& engine() const { return *m_engine; }
    // Snapshot of the current recording after draw alternatives/rollback.
    // Call after recording receivers, before preparing optional shading inputs.
    // This is consumer admission, not proof that pixels will be visible.
    [[nodiscard]] bool hasOpaqueMainDraws() const noexcept {
        for (const auto& item : m_dq->items())
            if ((item.viewMask & kDrawViewMain) && !item.translucent) return true;
        return false;
    }
    // Borrowed for this draw callback only. Copy values if needed later; they
    // describe a recording candidate, never proof of submission/presentation.
    const FrameViews& frameViews() const noexcept { return *m_frameViews; }
    // Project through the selected current raster view, including jitter, to
    // eye-local output pixels (top-left origin, no side-by-side offset).
    // Invalid slots/views, nonfinite, behind-camera and out-of-depth points
    // return empty; offscreen X/Y coordinates remain available for clipping.
    // This Drawable and its frame views are borrowed for the callback only.
    // Pass these pixels to drawTextForView with the same viewSlot.
    [[nodiscard]] std::optional<math::vec2> projectToScreen(
        const math::vec3& world, std::uint32_t viewSlot = 0) const noexcept;

private:
    Engine*    m_engine = nullptr;
    DrawQueue* m_dq = nullptr;
    TextPass* m_textPass = nullptr;
    const FrameViews* m_frameViews = nullptr;
    DrawSelectionScope* m_drawSelectionScope = nullptr;
    VkExtent2D m_framebufferExtent{0, 0};
    float m_presentationTimeSeconds = 0.0f;
    double m_precisePresentationTimeSeconds = 0.0;
};

} // namespace mgfx
