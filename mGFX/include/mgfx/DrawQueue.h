#pragma once
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <vulkan/vulkan.h>

#include "mgfx/DigitalPanelFrameSample.h"
#include "mgfx/EmissionFrameSample.h"
#include "mgfx/ContentTranslation.h"
#include "mgfx/ContentRadialScale.h"
#include "mgfx/DrawCapacity.h"
#include "mgfx/DrawFeatures.h"
#include "mgfx/TemporalRigidHistory.h"
#include "mgfx/math/AffineSphereTransform.h"
#include "mgfx/math/Types.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/vk/Mesh.h"

namespace mgfx {
class DigitalPanel;
struct DigitalPanelCell;

namespace vk { class Buffer; class Context; }
class MaterialLibrary;
class MeshPass;
namespace scene { class StaticSceneDrawCache; }

inline constexpr std::uint8_t kDrawViewMain=1u, kDrawViewReflection=2u,
    kDrawViewShadow=4u, kDrawViewAll=kDrawViewMain|kDrawViewReflection|kDrawViewShadow;

class DrawQueue {
public:
    // Sealed CPU result, owned by a generation's StaticSceneDrawCache. Stable
    // storage lets copied frame items borrow it; only DrawQueue publishes keys
    // and results. Public default construction provides no trusted result.
    class StaticWorldBounds {
    public:
        StaticWorldBounds() noexcept = default;

    private:
        friend class DrawQueue;

        [[nodiscard]] bool matches(const math::mat4& placement,
                                   const math::BoundingSphere& local) const noexcept {
            if (!m_initialized || m_local.radius != local.radius ||
                m_local.center.x != local.center.x ||
                m_local.center.y != local.center.y ||
                m_local.center.z != local.center.z) return false;
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    if (m_placement[column][row] != placement[column][row]) return false;
            return true;
        }

        math::mat4 m_placement{1.0f};
        math::BoundingSphere m_local{};
        math::BoundingSphere m_world{};
        VkBuffer m_instanceBuffer = VK_NULL_HANDLE;
        bool m_initialized = false;
        bool m_valid = false;
    };

    struct Item {
        const vk::Mesh* mesh         = nullptr;
        MaterialHandle  material     = kInvalidMaterial;
        math::mat4      groupModel   = math::mat4(1.0f);
        math::vec4      baseColorTint = math::vec4(1.0f);
        pbr::RenderMode renderMode   = pbr::RenderMode::Full;
        std::uint32_t   featureFlags = 0;
        math::vec4      extraData    = math::vec4(0.0f);
        VkBuffer        instanceBuf  = VK_NULL_HANDLE;
        VkDeviceSize    instanceOffset = 0;
        std::uint32_t   instanceCount = 1;
        // Added to the bound instance-buffer base. Static adopted batches bind
        // their shared scene buffer once at offset zero and express each spatial
        // range through Vulkan's native firstInstance field, enabling compatible
        // culling commands to be replayed as one multi-draw indirect packet.
        std::uint32_t   firstInstance = 0;
        bool            translucent   = false;
        bool            doubleSided   = false;
        bool            alphaTestedShadow = false;
        MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
        bool            isCompact     = false;
        // Mesh or aggregate instance bounds in groupModel-local space.
        math::BoundingSphere bounds{};
        // Full/compact instance bounds can already contain a wind allowance measured
        // in world metres. A later placement must not shrink that allowance.
        // Ordinary chunks use their separate pivot-aware compensation instead.
        bool boundsContainWorldWind = false;
        // Frame-local world sphere shared by culling, shadows and sorting.
        // Ordinary items compute it in FrameDrawIndex::rebuild; eligible static
        // templates may reuse a sealed exact-input result from their generation.
        math::BoundingSphere worldBounds{};
        // Published with worldBounds, independently of authored eligibility.
        // Unavailable bounds must stay out of GPU culling and render directly.
        bool                 worldBoundsValid = false;
        std::uint32_t        firstIndex = 0;
        std::uint32_t        indexCount = 0;
        bool                 hasSkinning = false;
        std::uint32_t        jointOffset = 0;
        VkBuffer             dynamicVbo = VK_NULL_HANDLE;
        VkDeviceSize         dynamicVboOffset = 0;
        
        VkBuffer             indirectBuf = VK_NULL_HANDLE;
        VkDeviceSize         indirectOffset = 0;
        std::uint32_t        indirectDrawCount = 0;
        std::uint32_t        indirectStride = 0;
        bool                 isIndirect = false;
        // True only for typed submissions whose instance-buffer/range semantics
        // are safe for bounded multi-draw packet coalescing. Compatibility still
        // requires identical material/mesh/push/buffer state and contiguous
        // generic-culling command slots.
        bool                 multiDrawPacketEligible = false;
        // Generic culling is opt-in per item. External instance buffers do not
        // expose CPU transforms/bounds, and deformation-heavy compact draws can
        // move outside their static envelope; those paths remain direct unless
        // a caller provides a trustworthy culling contract.
        bool                 cullingEligible = true;
        // Assigned only for CPU-authored opaque draws that enter the generic
        // indirect-culling stream. Direct/translucent/external draws retain
        // this sentinel and never address that stream.
        static constexpr std::uint32_t kNoCullingIndex = ~std::uint32_t{0};
        std::uint32_t        cullingIndex = kNoCullingIndex;
        // Borrowed only from stable cache storage, which must outlive frame use.
        // An overwritten/re-keyed snapshot is trusted only after input matching.
        // Appended to retain the order of existing aggregate initializer fields.
        const StaticWorldBounds* staticWorldBounds = nullptr;
        VkDescriptorSet digitalPanelSet = VK_NULL_HANDLE; // refreshed after cache replay
        std::uint64_t emissionCaptureId = 0;
        double emissionCaptureSeconds = 0;
        // Index into this queue's fixed frame-local translation records.
        static constexpr std::uint32_t kNoTranslationCapture = ~std::uint32_t{0};
        std::uint32_t translationCaptureIndex = kNoTranslationCapture;
        std::uint32_t scaleCaptureIndex = kNoTranslationCapture;

        // Experimental draw-item extensions (appended to preserve aggregate order).
        bool                 usesRefraction = false;
        bool                 waterVertex = false;
        std::uint8_t         viewMask = kDrawViewAll;
        // Coarse front-to-back camera depth band [0..7] assigned during opaque
        // frame planning so foreground occluders populate Early-Z before large
        // background room shells while preserving per-band material batching.
        std::uint8_t         opaqueDepthBand = 0U;
        // GPU-authored vertex streams may also own their non-indexed draw
        // count. In that case no Mesh topology/index buffer participates in
        // playback; the indirect command is a VkDrawIndirectCommand.
        bool                 nonIndexedIndirect = false;
        // The instance stream was authored outside the CPU draw queue (for
        // example by OpenCL/Vulkan interop or a renderer compute pass). Its
        // transforms/bounds are therefore not available to the generic
        // CPU-authored indirect culler and must remain on the direct playback
        // path unless a producer supplies its own indirect command stream.
        bool                 externalInstanceStream = false;
        // The vertex stream was authored outside the CPU mesh owner while the
        // mesh still supplies stable topology/index data. Dynamic vertex
        // positions are likewise opaque to the generic CPU culler.
        bool                 externalVertexStream = false;
        // Frozen material facts. Terrain reuses KHR slots, so even a partial
        // typed material must not be replayed as an ordinary material.
        bool                 hasTerrainLayerBindings = false;
        bool                 terrainLayersComplete = false;
        // Optional accepted-rigid predecessor contract. Only direct rigid
        // draws set temporalRigidCandidate; instanced/skinned/procedural paths
        // remain explicitly outside this first temporal-quality slice.
        TemporalObjectId     temporalObject{};
        std::uint32_t        temporalTransformIndex = 0U;
        bool                 temporalRigidCandidate = false;
        bool                 temporalRigidPredecessorValid = false;
        // Range into DrawQueue::temporalInstancePoses(), valid during this
        // frame's synchronous preparation; one pose per input instance.
        bool                 temporalInstances = false;
        std::uint32_t        temporalInstanceFirst = 0U;
        // Conservative snapshot of the material's scene-depth-water flag.
        bool                 usesSceneDepthWater = false;
        // True when mesh->vertexFormat() == vk::MeshVertexFormat::Rigid32 (32 B stride).
        bool                 rigid32Vertex = false;
        // True when instanceBuf holds 64-byte vk::StaticAffineInstance64 records.
        bool                 affine64Instance = false;
        // True when material binds a multi-slice DomainMaterialArrayUBO + 2D_ARRAY views.
        bool                 domainArrayMaterial = false;
    };

    // The initial terrain recipe uses the canonical joint word as four
    // UNORM8 weights. Never combine that payload with skinning, compact vertex
    // input or another authored effect interpreting the same channels.
    static bool terrainDrawSupported(const Item& item) noexcept {
        constexpr std::uint32_t allowed = pbr::kFeatureFlagAlwaysRender | pbr::kFeatureFlagLayeredTerrain |
            pbr::kFeatureFlagNoShadows | pbr::kFeatureFlagReflectionSingleSided;
        return item.terrainLayersComplete && item.hasTerrainLayerBindings &&
            item.executionClass == MaterialExecutionClass::ExtendedPbr &&
            item.mesh && item.mesh->vertexFormat() == vk::MeshVertexFormat::Canonical &&
            !item.rigid32Vertex && !item.affine64Instance && !item.domainArrayMaterial &&
            !item.isCompact && !item.hasSkinning && !item.translucent &&
            !item.alphaTestedShadow && !item.waterVertex && !item.nonIndexedIndirect &&
            !item.usesRefraction && !item.usesSceneDepthWater &&
            item.renderMode != pbr::RenderMode::ImplicitGBufferInjection &&
            static_cast<std::uint32_t>(item.renderMode) <=
                static_cast<std::uint32_t>(pbr::RenderMode::Unlit) &&
            (item.featureFlags & pbr::kFeatureFlagLayeredTerrain) != 0u &&
            (item.featureFlags & ~allowed) == 0u;
    }

    // Material classification is only a candidate: the same handle may be
    // used with skinning, compact data or caller overrides on another draw.
    // Resolve once during frame classification; unsupported intent keeps the
    // general unlit branch rather than losing a transform/emission behavior.
    // This strictly opaque pipeline interprets draw-tint alpha as a guide-only
    // brightness multiplier; RGB still tints the whole floor, and output alpha
    // remains opaque. Instance tint alpha does not affect this multiplier.
    static constexpr bool analyticGuideDrawSupported(const Item& item) noexcept {
        return !item.isCompact && !item.rigid32Vertex && !item.affine64Instance && !item.domainArrayMaterial &&
            !item.hasSkinning && !item.translucent &&
            !item.alphaTestedShadow && item.renderMode == pbr::RenderMode::Full &&
            (item.featureFlags & ~(pbr::kFeatureFlagNoShadows | pbr::kFeatureFlagAlwaysRender)) == 0u;
    }
    static constexpr bool digitalPanelDrawSupported(const Item& item) noexcept {
        return !item.isCompact&&!item.rigid32Vertex&&!item.affine64Instance&&!item.domainArrayMaterial&&!item.hasSkinning&&!item.translucent&&!item.alphaTestedShadow&&!item.isIndirect&&
            item.dynamicVbo==VK_NULL_HANDLE&&item.renderMode==pbr::RenderMode::Full&&
            (item.featureFlags & ~pbr::kFeatureFlagAlwaysRender)==pbr::kFeatureFlagNoShadows;
    }
    static constexpr bool emissionCaptureDrawSupported(const Item& item) noexcept {
        return !item.isCompact && !item.affine64Instance && !item.domainArrayMaterial && !item.hasSkinning && !item.translucent && !item.alphaTestedShadow &&
            !item.isIndirect && item.dynamicVbo==VK_NULL_HANDLE && item.renderMode==pbr::RenderMode::Full &&
            item.executionClass==MaterialExecutionClass::CorePbr && item.instanceCount==1 &&
            (item.featureFlags & pbr::kFeatureFlagNoShadows) &&
            !(item.featureFlags & ~(pbr::kFeatureFlagAlwaysRender | pbr::kFeatureFlagNoShadows | pbr::kFeatureFlagEmissiveScale |
                                   pbr::kFeatureFlagPathTravel | pbr::kFeatureFlagPathTravelOpen)) &&
            (!(item.featureFlags & pbr::kFeatureFlagPathTravelOpen) ||
             (item.featureFlags & pbr::kFeatureFlagPathTravel));
    }

    static constexpr MaterialExecutionClass opaqueExecutionClass(const Item& item) noexcept {
        if (item.executionClass == MaterialExecutionClass::OpaqueUnlitGuide) {
            return MaterialExecutionClass::OpaqueUnlitGuide;
        }
        if (item.executionClass == MaterialExecutionClass::OpaqueUnlit ||
            item.executionClass == MaterialExecutionClass::OpaqueUnlitTextured) {
            const std::uint32_t commonFlags = pbr::kFeatureFlagNoShadows |
                pbr::kFeatureFlagAlwaysRender | pbr::kFeatureFlagGroupOrthoUniform |
                pbr::kFeatureFlagGroupIdentity | pbr::kFeatureFlagEmissiveScale;
            const std::uint32_t compactFlags = commonFlags |
                pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust |
                pbr::kFeatureFlagEpiSculptKinetic | pbr::kFeatureFlagCompactKinetic;
            const std::uint32_t allowedFlags = item.isCompact ? compactFlags : commonFlags;
            const bool domainArraySupported =
                item.executionClass == MaterialExecutionClass::OpaqueUnlitTextured &&
                item.affine64Instance && !item.isCompact;
            const bool supported = (!item.domainArrayMaterial || domainArraySupported) &&
                !item.hasSkinning &&
                !item.translucent && !item.alphaTestedShadow &&
                item.renderMode == pbr::RenderMode::Full &&
                (item.featureFlags & ~allowedFlags) == 0u;
            return supported ? item.executionClass
                             : MaterialExecutionClass::CorePbr;
        }
        if (item.executionClass == MaterialExecutionClass::TranslucentUnlit) {
            return MaterialExecutionClass::CorePbr;
        }
        return item.executionClass;
    }

    static constexpr MaterialExecutionClass translucentExecutionClass(const Item& item) noexcept {
        if (item.executionClass == MaterialExecutionClass::TranslucentUnlit) {
            const bool supported = !item.isCompact && !item.rigid32Vertex && !item.affine64Instance && !item.domainArrayMaterial &&
                !item.hasSkinning &&
                item.translucent &&
                item.renderMode == pbr::RenderMode::Full &&
                (item.featureFlags & ~(pbr::kFeatureFlagAlwaysRender | pbr::kFeatureFlagNoShadows |
                                       pbr::kFeatureFlagEmissiveScale)) == 0u;
            return supported ? MaterialExecutionClass::TranslucentUnlit
                             : MaterialExecutionClass::CorePbr;
        }
        return MaterialExecutionClass::CorePbr;
    }

    // The generic culling buffers own CPU-authored unskinned opaque commands.
    // A valid affine rest-pose bound does not enclose palette-deformed vertices.
    // Match CPU frustum fail-open: skinning stays direct until a posed-bound
    // contract exists, even when the caller opts into culling eligibility.
    // Keep this classification beside Item so frame planning and stream
    // preparation cannot drift into separate definitions of eligibility.
    static constexpr bool usesGenericCulling(const Item& item) noexcept {
        return (item.viewMask & kDrawViewMain) != 0 &&
               (item.featureFlags & pbr::kFeatureFlagAlwaysRender) == 0u &&
               item.cullingEligible && item.worldBoundsValid &&
               !item.translucent && !item.isIndirect && !item.hasSkinning &&
               !item.externalInstanceStream && !item.externalVertexStream;
    }

    // Shared by production classification and isolated index assignment. Static
    // snapshots reuse a result only for the same sphere and placement. Every
    // other item retains adjacent exact-matrix transform reuse on the stack.
    static void prepareItemWorldBounds(
            Item& item, math::AffineSphereTransform& transform) noexcept {
        const auto* prepared = item.staticWorldBounds;
        if (prepared && !item.translucent && !item.hasSkinning &&
            !item.isCompact && !item.isIndirect &&
            item.dynamicVbo == VK_NULL_HANDLE && !item.boundsContainWorldWind &&
            item.multiDrawPacketEligible &&
            item.instanceBuf == prepared->m_instanceBuffer &&
            prepared->matches(item.groupModel, item.bounds)) {
            item.worldBounds = prepared->m_world;
            item.worldBoundsValid = prepared->m_valid;
            return;
        }
        if (!transform.matches(item.groupModel)) transform.reset(item.groupModel);
        item.worldBoundsValid =
            item.bounds.radius > 0.0f &&
            transform.tryTransform(item.bounds, item.worldBounds,
                                   item.boundsContainWorldWind ? 1.0 : 0.0) &&
            item.worldBounds.radius > 0.0f;
        if (!item.worldBoundsValid) {
            // Existing CPU sphere and bucket helpers fail open for this sentinel.
            item.worldBounds = math::BoundingSphere{math::vec3(0.0f), 0.0f};
        }
    }

    // Low-level helper for isolated callers/contracts. Engine production frames
    // assign the same indices while rebuilding FrameDrawIndex so culling,
    // planning and raster classification happen in one authoritative pass.
    // Keeping the predicate here still gives both paths one eligibility rule.
    static std::uint32_t assignGenericCullingIndices(std::span<Item> items) noexcept {
        std::uint32_t count = 0;
        math::AffineSphereTransform boundsTransform{};
        for (auto& item : items) {
            item.cullingIndex = Item::kNoCullingIndex;
            prepareItemWorldBounds(item, boundsTransform);
            if (usesGenericCulling(item)) {
                item.cullingIndex = count++;
            }
        }
        return count;
    }

    // Assigns sequential generic culling indices in the exact state-sorted
    // opaque bucket playback order (opaqueBuckets[0..N]). Consecutive sub-mesh
    // chunks or identical-state draws within a bucket therefore occupy
    // contiguous VkDrawIndexedIndirectCommand slots in the GPU culler's output
    // buffer, enabling cache-coherent indirect reads and multi-draw indirect
    // (vkCmdDrawIndexedIndirect with drawCount > 1) batch coalescing.
    template <std::size_t BucketCount>
    static std::uint32_t assignSortedGenericCullingIndices(
        std::vector<Item>& items,
        const std::array<std::vector<std::uint32_t>, BucketCount>& opaqueBuckets) noexcept {
        math::AffineSphereTransform boundsTransform{};
        for (auto& item : items) {
            item.cullingIndex = Item::kNoCullingIndex;
            if (!item.worldBoundsValid && item.bounds.radius > 0.0f) {
                prepareItemWorldBounds(item, boundsTransform);
            }
        }
        std::uint32_t count = 0;
        for (const auto& bucket : opaqueBuckets) {
            for (const std::uint32_t idx : bucket) {
                if (idx < items.size() && usesGenericCulling(items[idx])) {
                    items[idx].cullingIndex = count++;
                }
            }
        }
        return count;
    }

    static std::uint32_t countAssignedGenericCullingIndices(
        std::span<const Item> items) noexcept {
        std::uint32_t count = 0;
        for (const auto& item : items) {
            if (item.cullingIndex != Item::kNoCullingIndex) {
                ++count;
            }
        }
        return count;
    }

    DrawQueue(vk::Context& ctx, uint32_t framesInFlight,
              uint32_t maxInstancesPerFrame, MaterialLibrary* matLib,
              MeshPass* meshPass,
              uint32_t maxDrawItemsPerFrame = kDefaultDrawItemCapacity,
              uint32_t maxTemporalInstancesPerFrame = 0U);
    ~DrawQueue();

    // Reject an unavailable frame slot before changing queued items or arena
    // selection. The host must retire the slot before a valid reset.
    void resetPerFrame(uint32_t frameIndex);

    // Replay immutable resident opaque scene submissions. Cache storage is
    // reserved cold; placement/producer changes rebuild through normal typed
    // admission. Dynamic presentation tint and emissiveScale patch the copied
    // frame items in-place while preserving precomputed StaticWorldBounds.
    void drawStaticScene(scene::StaticSceneDrawCache& cache,
                         const math::mat4& placement = math::mat4(1.0f),
                         const math::vec4& baseColorTint = math::vec4(1.0f),
                         float emissiveScale = 1.0f);

    // Prefer typed options, which validate and encode feature payloads here.
    // The compatibility overload accepts already-encoded flags/data unchanged.
    // Both direct paths admit every mesh chunk before appending any items.
    // Capacity refusal preserves queued items; prior resource preparation and
    // material freezing are separate side effects and are not rolled back.
    void draw(const vk::Mesh& mesh, MaterialHandle material, const math::mat4& model,
              const math::vec4& baseColorTint = math::vec4(1.0f),
              const DrawOptions& options = {});
    void draw(const vk::Mesh& mesh, MaterialHandle material, const math::mat4& model,
              const math::vec4& baseColorTint, pbr::RenderMode renderMode,
              std::uint32_t featureFlags, bool doubleSided, bool hasSkinning = false,
              const math::vec4& extraData = math::vec4(0.0f),
              TemporalObjectId temporalObject = {});

    // Copied full/compact inputs preflight count, whole-call item capacity and
    // aligned arena bytes before upload. Capacity refusal throws DrawCapacityError
    // and preserves items/arena; prior material freezing is a separate effect.
    // Caller-authored full-instance bounds must include the world-metre wind
    // allowance when windSway is enabled, including gusts when their bit is set,
    // just like the computed aggregate.
    void drawInstanced(const vk::Mesh& mesh, MaterialHandle material,
                       std::span<const vk::InstanceData> instances,
                       const math::mat4& groupModel = math::mat4(1.0f),
                       const math::vec4& baseColorTint = math::vec4(1.0f),
                       const DrawOptions& options = {},
                       const math::BoundingSphere* precomputedBounds = nullptr);
    void drawInstanced(const vk::Mesh& mesh, MaterialHandle material,
                       std::span<const vk::InstanceData> instances,
                       const math::mat4& groupModel, const math::vec4& baseColorTint,
                       pbr::RenderMode renderMode, std::uint32_t featureFlags,
                       bool doubleSided, bool hasSkinning = false,
                       const math::vec4& extraData = math::vec4(0.0f));

    // A synchronous whole-batch submission. Inputs and mesh/material owners
    // remain valid and unmodified for the call, and native owners must outlive
    // the frame. The caller serializes access to the queue and current slot.
    // This initial path accepts opaque, non-skinned, non-deforming full
    // instances with Full render mode. bounds is a conservative sphere in
    // groupModel-local space. Empty instance groups are skipped entirely.
    struct OpaqueInstanceGroup {
        const vk::Mesh* mesh = nullptr;
        MaterialHandle material = kInvalidMaterial;
        std::span<const vk::InstanceData> instances{};
        math::mat4 groupModel{1.0f};
        math::vec4 baseColorTint{1.0f};
        DrawOptions options{};
        math::BoundingSphere bounds{};
    };
    void drawOpaqueInstanceBatch(std::span<const OpaqueInstanceGroup> groups);
    void drawCompactInstanced(const vk::Mesh& mesh, MaterialHandle material,
                              std::span<const vk::CompactInstanceData> instances,
                              const math::mat4& groupModel = math::mat4(1.0f),
                              const math::vec4& baseColorTint = math::vec4(1.0f),
                              const DrawOptions& options = {});
    void drawCompactInstanced(const vk::Mesh& mesh, MaterialHandle material,
                              std::span<const vk::CompactInstanceData> instances,
                              const math::mat4& groupModel, const math::vec4& baseColorTint,
                              pbr::RenderMode renderMode, std::uint32_t featureFlags,
                              bool doubleSided, bool hasSkinning = false,
                              const math::vec4& extraData = math::vec4(0.0f));

    // The producer owns buffer lifetime, backing size, and synchronization through
    // GPU use. Zero instances or a null buffer publish nothing. Item capacity is
    // admitted for the whole call before publication; refusal changes no items or
    // arena bytes, though earlier native preparation is separate.
    // Unbounded transforms have unknown bounds for culling and spatial ordering.
    // Typed options submit the whole mesh; raw flags preserve its chunk ranges.
    void drawExternalInstanced(const vk::Mesh& mesh, MaterialHandle material,
                               VkBuffer instanceBuf, VkDeviceSize instanceOffset,
                               std::uint32_t instanceCount,
                               const math::mat4& groupModel = math::mat4(1.0f),
                               const math::vec4& baseColorTint = math::vec4(1.0f),
                               const DrawOptions& options = {});
    void drawExternalInstanced(const vk::Mesh& mesh, MaterialHandle material,
                               VkBuffer instanceBuf, VkDeviceSize instanceOffset,
                               std::uint32_t instanceCount,
                               const math::mat4& groupModel, const math::vec4& baseColorTint,
                               pbr::RenderMode renderMode, std::uint32_t featureFlags,
                               bool doubleSided, bool hasSkinning = false,
                               const math::vec4& extraData = math::vec4(0.0f),
                               std::uint8_t viewMask = kDrawViewAll);

    // External instance storage with a caller-attested aggregate bound; the
    // producer also owns buffer lifetime, backing size, and synchronization.
    // Unlike generic external buffers, this path may enter FrameDrawIndex's
    // GPU culling/indirect stream because the caller supplies the exact
    // group-local envelope used by Early/Late culling.
    // Wind-enabled supplied bounds must include the unscaled world-metre wind
    // allowance before groupModel; placement admission preserves that allowance.
    // Optional chunk bounds enclose the same resident instances before
    // groupModel. Every chunk must participate in a complete triangle-list
    // partition; all bounds/ranges/capacity admit before any item is published.
    void drawExternalInstancedBounded(
        const vk::Mesh& mesh, MaterialHandle material,
        VkBuffer instanceBuf, VkDeviceSize instanceOffset,
        std::uint32_t instanceCount, const math::BoundingSphere& bounds,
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

    void drawExternalInstancedRadial(
        const vk::Mesh& mesh, MaterialHandle material,
        VkBuffer instanceBuf, VkDeviceSize instanceOffset,
        const math::BoundingSphere& restBounds, math::vec2 center,
        float factor, float minScale, float maxScale, const math::mat4& worldFromContent,
        const math::vec4& baseColorTint, const DrawOptions& options,
        std::uint32_t firstInstance = 0);

    // External storage follows the same producer and whole-call admission
    // contract as drawExternalInstanced above.
    // Shares the external full-instance lifetime, bounds and admission contract.
    void drawExternalCompactInstanced(const vk::Mesh& mesh, MaterialHandle material,
                                      VkBuffer instanceBuf, VkDeviceSize instanceOffset,
                                      std::uint32_t instanceCount,
                                      const math::mat4& groupModel = math::mat4(1.0f),
                                      const math::vec4& baseColorTint = math::vec4(1.0f),
                                      const DrawOptions& options = {});
    void drawExternalCompactInstanced(const vk::Mesh& mesh, MaterialHandle material,
                                      VkBuffer instanceBuf, VkDeviceSize instanceOffset,
                                      std::uint32_t instanceCount,
                                      const math::mat4& groupModel, const math::vec4& baseColorTint,
                                      pbr::RenderMode renderMode, std::uint32_t featureFlags,
                                      bool doubleSided, bool hasSkinning = false,
                                      const math::vec4& extraData = math::vec4(0.0f),
                                      std::uint8_t viewMask = kDrawViewAll);

    // Draw mesh topology with a GPU-authored canonical Vertex stream. The
    // mesh remains the owner of index topology/chunks; only binding 0 is
    // substituted. The stream stays on direct playback because CPU culling
    // cannot inspect its dynamic positions.
    void drawExternalVertexStream(const vk::Mesh& topologyMesh, MaterialHandle material,
                                  VkBuffer vertexBuf, VkDeviceSize vertexOffset,
                                  const math::mat4& groupModel = math::mat4(1.0f),
                                  const math::vec4& baseColorTint = math::vec4(1.0f),
                                  pbr::RenderMode renderMode = pbr::RenderMode::Full,
                                  std::uint32_t featureFlags = 0U,
                                  bool doubleSided = false,
                                  const math::vec4& extraData = math::vec4(0.0f),
                                  bool translucent = false);

    // Draw a renderer-authored canonical Vertex stream whose active vertex
    // count is GPU-authored as VkDrawIndirectCommand. No mesh/index topology
    // participates: this is the reusable path for bounded procedural surfaces
    // such as particle-fluid isosurfaces. The caller supplies conservative
    // local bounds because generic CPU culling cannot inspect dynamic vertices.
    void drawExternalVertexIndirect(MaterialHandle material,
                                    VkBuffer vertexBuf, VkDeviceSize vertexOffset,
                                    VkBuffer indirectBuf, VkDeviceSize indirectOffset,
                                    const math::BoundingSphere& bounds,
                                    const math::mat4& groupModel = math::mat4(1.0f),
                                    const math::vec4& baseColorTint = math::vec4(1.0f),
                                    pbr::RenderMode renderMode = pbr::RenderMode::Full,
                                    std::uint32_t featureFlags = 0U,
                                    bool doubleSided = false,
                                    const math::vec4& extraData = math::vec4(0.0f));

    [[nodiscard]] bool drawExternalTranslucentVertexStream(
        const vk::Mesh& topologyMesh, MaterialHandle material,
        VkBuffer vertexBuf, VkDeviceSize vertexOffset,
        const math::mat4& groupModel, const math::vec4& baseColorTint,
        pbr::RenderMode renderMode, std::uint32_t featureFlags,
        bool doubleSided, const math::vec4& extraData);
    [[nodiscard]] bool drawExternalTranslucentVertexIndirect(
        MaterialHandle material, VkBuffer vertexBuf, VkDeviceSize vertexOffset,
        VkBuffer indirectBuf, VkDeviceSize indirectOffset,
        const math::BoundingSphere& bounds, const math::mat4& groupModel,
        const math::vec4& baseColorTint, pbr::RenderMode renderMode,
        std::uint32_t featureFlags, bool doubleSided, const math::vec4& extraData);

    // Both overloads ignore zero counts, null buffers, unsupported mesh layouts
    // or topology, and command intervals that cannot be recorded. An eligible
    // request admits one item or reports the frame item-capacity refusal. Instance
    // bounds are unknown. The mesh and both buffers are borrowed; the caller
    // keeps them alive through recording and GPU use and owns command contents,
    // backing sizes and synchronization.
    // Both full and compact instance layouts require a canonical mesh.
    void drawExternalIndexedIndirect(const vk::Mesh& mesh, MaterialHandle material,
                                     VkBuffer indirectBuf, VkDeviceSize indirectOffset,
                                     std::uint32_t drawCount, std::uint32_t stride,
                                     VkBuffer instanceBuf, VkDeviceSize instanceOffset,
                                     const math::mat4& groupModel = math::mat4(1.0f),
                                     const math::vec4& baseColorTint = math::vec4(1.0f),
                                     const DrawOptions& options = {});
    void drawExternalIndexedIndirect(const vk::Mesh& mesh, MaterialHandle material,
                                     VkBuffer indirectBuf, VkDeviceSize indirectOffset,
                                     std::uint32_t drawCount, std::uint32_t stride,
                                     VkBuffer instanceBuf, VkDeviceSize instanceOffset,
                                     const math::mat4& groupModel, const math::vec4& baseColorTint,
                                     pbr::RenderMode renderMode, std::uint32_t featureFlags = 0,
                                     bool doubleSided = false, bool hasSkinning = false,
                                     const math::vec4& extraData = math::vec4(0.0f),
                                     bool isCompact = false);

    // The writable span is borrowed for the current frame's collection. Fill
    // every record before the collection callback returns; do not retain or
    // write it after that callback or frame-slot reuse. A supplied sphere asserts
    // aggregate group-local bounds for all records, including the world-metre
    // wind allowance when enabled. Accurate transparent sorting requires bounds.
    // Without bounds all world-bound consumers, including opaque ordering, see
    // an unknown bound and fail open. Nonzero full mapped submissions reject
    // skinning; compact skinning retains its per-instance palette offsets.
    // Capacity failures preserve items/arena; prior material freezing is separate.
    std::span<vk::InstanceData> drawInstancedDirect(
        const vk::Mesh& mesh, MaterialHandle material, std::size_t instanceCount,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        const DrawOptions& options = {},
        const math::BoundingSphere* precomputedBounds = nullptr);
    std::span<vk::InstanceData> drawInstancedDirect(
        const vk::Mesh& mesh, MaterialHandle material, std::size_t instanceCount,
        const math::mat4& groupModel, const math::vec4& baseColorTint,
        pbr::RenderMode renderMode, std::uint32_t featureFlags,
        bool doubleSided, bool hasSkinning = false,
        const math::vec4& extraData = math::vec4(0.0f),
        std::optional<math::BoundingSphere> groupBounds = std::nullopt);
    std::span<vk::CompactInstanceData> drawCompactInstancedDirect(
        const vk::Mesh& mesh, MaterialHandle material, std::size_t instanceCount,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        const DrawOptions& options = {},
        const math::BoundingSphere* precomputedBounds = nullptr);
    // A missing mesh pass, or one without translucent pipelines, rejects these
    // optional draws without consuming queue/instance capacity. Direct access
    // returns an empty span; opaque submission remains available.
    void drawTranslucent(const vk::Mesh& mesh, MaterialHandle material,
                         const math::mat4& model,
                         const math::vec4& baseColorTint = math::vec4(1.0f),
                         const DrawOptions& options = {});
    void drawTranslucent(const vk::Mesh& mesh, MaterialHandle material,
                         const math::mat4& model, const math::vec4& baseColorTint,
                         pbr::RenderMode renderMode, std::uint32_t featureFlags,
                         bool doubleSided, bool hasSkinning = false,
                         const math::vec4& extraData = math::vec4(0.0f),
                         TemporalObjectId temporalObject = {});
    void drawTranslucentInstanced(const vk::Mesh& mesh, MaterialHandle material,
                                  std::span<const vk::InstanceData> instances,
                                  const math::mat4& groupModel = math::mat4(1.0f),
                                  const math::vec4& baseColorTint = math::vec4(1.0f),
                                  const DrawOptions& options = {},
                                  const math::BoundingSphere* precomputedBounds = nullptr);
    void drawTranslucentInstanced(const vk::Mesh& mesh, MaterialHandle material,
                                  std::span<const vk::InstanceData> instances,
                                  const math::mat4& groupModel, const math::vec4& baseColorTint,
                                  pbr::RenderMode renderMode, std::uint32_t featureFlags,
                                  bool doubleSided, bool hasSkinning = false,
                                  const math::vec4& extraData = math::vec4(0.0f));
    std::span<vk::InstanceData> drawTranslucentInstancedDirect(
        const vk::Mesh& mesh, MaterialHandle material, std::size_t instanceCount,
        const math::mat4& groupModel = math::mat4(1.0f),
        const math::vec4& baseColorTint = math::vec4(1.0f),
        const DrawOptions& options = {},
        const math::BoundingSphere* precomputedBounds = nullptr);

    const std::vector<Item>& items() const { return m_items; }
    [[nodiscard]] std::span<const TemporalRigidPose> temporalInstancePoses() const noexcept {
        return m_temporalInstancePoses;
    }
    void updateDigitalPanel(DigitalPanel&,std::span<const DigitalPanelCell>,double logicalSeconds,float scanPhase,float pulse);
    // Both sides of the swap must retain the complete generation reservation.
    // The caller prepares out before frame work; publication never grows it.
    void takeItems(std::vector<Item>& out) {
        requireDrawCapacity(DrawCapacityStage::PublicationItems,
                            m_drawItemCapacity, out.capacity(),
                            "DrawQueue::takeItems");
        prepareDigitalItems();
        prepareEmissionItems();
        out.swap(m_items);
    }
    [[nodiscard]] uint32_t drawItemCapacity() const noexcept {
        return m_drawItemCapacity;
    }
    uint32_t currentFrame() const { return m_currentFrameForArena; }
    [[nodiscard]] const DigitalPanelFrameSample& digitalPanelFrameSample() const noexcept { return m_digitalPanelFrameSample; }
    [[nodiscard]] const EmissionFrameSample& emissionFrameSample() const noexcept { return m_emissionFrameSample; }

private:
    friend class Drawable;
    // Pure preflight shared by checked Drawable admission and raw queue entry.
    // Validates the command interval and the MeshPass-owned recording capacity;
    // does not inspect command contents or acquire any backing/leases.
    [[nodiscard]] bool canDrawIndexedIndirect(VkDeviceSize offset,
        std::uint32_t drawCount, std::uint32_t stride) const noexcept;
    [[nodiscard]] bool canSubmitIndexedIndirect(const vk::Mesh& mesh,
        VkBuffer indirectBuf, VkDeviceSize indirectOffset, std::uint32_t drawCount,
        std::uint32_t stride, VkBuffer instanceBuf) const noexcept;
    void publishIndexedIndirect(Item base, VkBuffer indirectBuf,
        VkDeviceSize indirectOffset, std::uint32_t drawCount, std::uint32_t stride,
        VkBuffer instanceBuf, VkDeviceSize instanceOffset);
    [[nodiscard]] bool canDrawTemporalInstances(const vk::Mesh& mesh, MaterialHandle material,
        std::span<const vk::InstanceData> instances, std::span<const TemporalObjectId> identities,
        const math::mat4& groupModel, const math::vec4& tint) const noexcept;
    [[nodiscard]] bool drawTemporalInstances(const vk::Mesh& mesh, MaterialHandle material,
        std::span<const vk::InstanceData> instances, std::span<const TemporalObjectId> identities,
        const math::mat4& groupModel, const math::vec4& tint, bool doubleSided);
    // Used only while the frame's draw list is still being collected.
    void eraseItems(std::size_t first,std::size_t last) noexcept;
    void rollbackItems(std::size_t count) noexcept { if (count <= m_items.size()) eraseItems(count,m_items.size()); }

    void prepareDigitalItems();
    void prepareEmissionItems();
    struct MaterialDrawTraits {
        bool doubleSided = false;
        bool alphaTestedShadow = false;
        bool usesSceneRefraction = false;
        bool usesSceneDepthWater = false;
        MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
        bool hasTerrainLayerBindings = false;
        bool terrainLayersComplete = false;
        bool domainArrayMaterial = false;
    };

    [[nodiscard]] MaterialDrawTraits materialTraits(
        MaterialHandle material, bool requestedDoubleSided) const;
    void applyMaterialTraits(Item& item, const MaterialDrawTraits& traits) const noexcept;
    [[nodiscard]] Item makeBaseItem(
        const vk::Mesh& mesh,
        MaterialHandle material,
        const math::mat4& groupModel,
        const math::vec4& baseColorTint,
        const DrawOptions& options,
        DrawVertexLayout layout) const;
    // Typed validation/encoding and compatibility bitfields meet here. Do not
    // decode raw flags into DrawFeatures: several payload lanes are contextual.
    [[nodiscard]] Item makeEncodedBaseItem(
        const vk::Mesh& mesh,
        MaterialHandle material,
        const math::mat4& groupModel,
        const math::vec4& baseColorTint,
        pbr::RenderMode renderMode,
        std::uint32_t featureFlags,
        bool doubleSided,
        bool hasSkinning,
        const math::vec4& extraData) const;

    enum class WorldBoundsPreparation { Deferred, Immediate };
    enum class ExternalInstanceTopology { WholeMesh, Chunks };
    void publishExternalInstances(Item base, VkBuffer instanceBuf,
                                  VkDeviceSize instanceOffset, std::uint32_t instanceCount,
                                  ExternalInstanceTopology topology,
                                  WorldBoundsPreparation bounds, const char* caller);
    void appendDirectChunks(const Item& base, WorldBoundsPreparation bounds,
                            const char* caller);
    // Read-only CPU instance inputs share admission/upload/publication after
    // encoding. Writable spans and external producers have separate contracts.
    void appendFullInstances(Item base, std::span<const vk::InstanceData> instances,
                             const math::BoundingSphere* precomputedBounds,
                             WorldBoundsPreparation bounds, const char* caller);
    void appendCompactInstances(Item base, std::span<const vk::CompactInstanceData> instances,
                                WorldBoundsPreparation bounds, const char* caller);

    struct ArenaSlice {
        void*        data   = nullptr;
        VkDeviceSize offset = 0;
    };

    [[nodiscard]] ArenaSlice allocateInstanceBytes(
        VkDeviceSize bytes, VkDeviceSize alignment, const char* caller);
    [[nodiscard]] ArenaSlice reserveMappedInstances(
        std::size_t count, std::size_t stride, std::size_t itemsToPublish,
        const char* caller);
    static void setInstanceBounds(Item& item, const math::BoundingSphere* bounds) noexcept;
    [[nodiscard]] std::span<vk::InstanceData> publishMappedFullInstances(
        Item base, std::size_t count, const math::BoundingSphere* bounds,
        WorldBoundsPreparation preparation, const char* caller);
    void admitItems(std::size_t itemsPerGroup, std::size_t groupCount,
                    const char* caller) const;
    [[nodiscard]] static VkDeviceSize checkedInstanceBytes(
        std::size_t count, std::size_t stride);

    struct InstanceArena {
        std::unique_ptr<vk::Buffer> buf;
        VkDeviceSize                capacity   = 0;
        VkDeviceSize                byteOffset = 0;
    };

    vk::Context* m_ctx;
    MaterialLibrary* m_matLib;
    MeshPass* m_meshPass;
    const uint32_t m_drawItemCapacity;
    uint32_t m_currentFrameForArena = 0;
    std::uint64_t m_frameSerial = 0;
    DigitalPanelFrameSample m_digitalPanelFrameSample{};
    EmissionFrameSample m_emissionFrameSample{};
    struct ScaleCapture {
        std::uint64_t id=0;
        double seconds=0;
        ResolvedContentRadialScale resolved{};
    };
    std::array<ScaleCapture,8> m_scaleCaptures{};
    std::size_t m_scaleCaptureCount=0;
    struct TranslationCapture {
        std::uint64_t id=0;
        double seconds=0;
        ResolvedContentTranslation resolved{};
    };
    std::array<TranslationCapture,8> m_translationCaptures{};
    std::size_t m_translationCaptureCount=0;

    std::vector<InstanceArena> m_instanceArenas;
    std::unique_ptr<vk::Buffer> m_identityInstanceBuf;
    std::vector<Item> m_items;
    std::uint32_t m_maxTemporalInstancesPerFrame = 0U;
    std::vector<TemporalRigidPose> m_temporalInstancePoses;
};

} // namespace mgfx
