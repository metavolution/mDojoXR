#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/DrawCapacity.h"
#include "mgfx/DrawCommandCounts.h"
#include "mgfx/MeshAmbientProbe.h"
#include "mgfx/Drawable.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/FrameRenderPlan.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/PresentationAttachmentPolicy.h"
#include "mgfx/TemporalDepthHistory.h"
#include "mgfx/MeshRecipeReport.h"
#include "mgfx/IndirectDrawRecordingPolicy.h"
#include "mgfx/pbr/Tonemap.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/IRenderPass.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <string>

namespace mgfx {

struct MeshPassConfig {
    VkFormat hdrFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkDescriptorSetLayout viewSetLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout materialSetLayout = VK_NULL_HANDLE;
    bool translucentEnabled = true;
    // Explicit construction-time opt-in for the 48-byte water vertex ABI.
    bool waterVerticesEnabled = false;
    // Explicit construction-time opt-in for 32-byte RigidVertex32 direct-output ABI.
    bool rigid32VerticesEnabled = false;
    MeshAmbientProbe ambientProbe = MeshAmbientProbe::Stable;
    bool fullDirectLighting = false;
    std::uint32_t framesInFlight = 2;
    std::uint32_t maxDrawItemsPerFrame = kDefaultDrawItemCapacity;
    // When engaged, restricts compilation to the generation's immutable
    // G-Buffer attachment plan; otherwise both attachment layouts are admitted.
    std::optional<bool> writeNormalGBufferConstraint = std::nullopt;
    // Rasterization samples of the colour/depth targets this pass draws into
    // (construction-owned; >1 only on the direct-forward presentation path).
    VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
    // Direct-forward presentation: fragments write display-referred colour
    // (mesh.frag MGFX_MESH_DIRECT_OUTPUT). Requires an HDR-only (no normal
    // G-buffer) plan; the colour target is the eye image, not an HDR target.
    bool directOutput = false;
    bool inlineUnlitMaterials = false; // cold dedicated-fragment choice, direct only
    // When present, the direct curve is compiled into every fragment family.
    // Absence retains runtime selection for standalone pass callers. Engine
    // supplies its resolved generation curve; exposure/dither remain scalars.
    std::optional<pbr::TonemapCurve> directTonemapCurve = std::nullopt;
    // Dynamic-rendering scope attaches a VK_EXT_fragment_density_map image.
    bool fragmentDensityMap = false;
    // Dynamic-rendering VK_KHR_multiview viewMask (0 = non-multiview, 0x3 = stereo).
    std::uint32_t viewMask = 0;
    bool analyticUnlitGuides = false;
    bool texturedUnlitMaterials = false; // direct albedo-only family; cold opt-in
    // Direct-forward directional shadow cascade count (1 enables single-cascade specialization).
    std::uint32_t shadowCascadeCount = 3;
    VkDescriptorSetLayout digitalPanelSetLayout = VK_NULL_HANDLE;

    // S5 additions
    PresentationAttachmentPlan attachments{};
    bool directionalPairLighting = false;
    bool clusteredStudioPbr = false;
    bool planarReflectionOnly = false;
    bool reflectionVertexClipEnabled = false;
    bool allowLiteralReload = false;
    // Cold A/B preparation retains loaded shader identities for all families.
    bool allowColdSolidPreparation = false;
    IndirectDrawRecordingPolicy indirectDrawRecording{};
    // Composite 4x opaque, one-sample translucent scope; direct stays uniform.
    bool singleSampleTranslucency = false;
    bool terrainLayersEnabled = false;
    // False omits CompactInstanceData pipeline families; full-layout families remain.
    // Rebuilds and literal reloads retain this construction-time selection.
    bool compactInstancePipelines = true;
    // False omits ordinary masked opaque families; translucency and reflection fallback remain.
    bool opaqueAlphaMaskPipelines = true;
    // Optional immutable construction manifest for ordinary masked opaque slots.
    // This bounds construction; prepareRecipes never creates omitted slots.
    std::optional<OpaqueAlphaMaskRecipeSelection> opaqueAlphaMaskRecipeSelection = std::nullopt;
    // Ordinary solid ready lanes. Construction selects the initial mask; explicit
    // cold publication may grow it when allowColdSolidPreparation is enabled.
    std::optional<OpaqueSolidRecipeSelection> opaqueSolidRecipeSelection = std::nullopt;
    TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
};

class MeshPass : public IRenderPass {
    struct LiteralRecipe {
        vk::Pipeline::CreateInfo info;
        std::vector<VkSpecializationMapEntry> specializationEntries;
        std::vector<std::byte> specializationData;
        bool terrainLayers = false;
        const vk::Pipeline* pipeline = nullptr;
    };
    using LiteralRegistry = std::vector<LiteralRecipe>;
public:
    [[nodiscard]] DrawCommandCounts drawCommandCounts() const noexcept { return m_drawCommandCounts; }
    // One capture-frame diagnostic, controlled by the Engine recording scope.
    void setCaptureDiagnostics(bool enabled, bool unlitProbe = false) noexcept {
        m_captureDiagnostic = enabled;
        m_captureDiagnosticProbe = enabled && unlitProbe;
        m_captureDiagnosticProbeDraw = false;
        m_captureDiagnosticOpaque = false;
        m_captureDiagnosticPass = 0;
    }
    using MeshSurfacePass = MeshRecipeSurface;

    enum class PipelineMode : std::uint8_t {
        OpaqueSolid = 0,
        OpaqueAlphaMask,
        OpaqueImplicit,
        Translucent,
        Water,
        Count
    };

    struct PipelineConfig {
        VkFormat hdrFormat = VK_FORMAT_UNDEFINED;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        VkDescriptorSetLayout viewSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout materialSetLayout = VK_NULL_HANDLE;
        bool translucentEnabled = true;
        VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
        bool directOutput = false;
        bool fragmentDensityMap = false;
        std::uint32_t viewMask = 0;
        bool planarReflectionOnly = false;
        bool reflectionVertexClipEnabled = false;
        bool singleSampleTranslucency = false;
    };

    struct DrawStats {
        std::uint32_t drawCount = 0;
        std::uint32_t instanceCount = 0;
        std::uint32_t indexCount = 0;
    };

    // Command-buffer-local bind cache used only while replaying one mesh or
    // shadow pass. It never owns Vulkan resources and never survives a pass
    // invocation. Sharing one instance across preclassified buckets (or fused
    // opaque + translucent passes and shadow atlas tiles) inside the same
    // dynamic-rendering scope avoids redundant descriptor-set, push-constant,
    // and VBO/IBO/InstanceBuffer rebinds across pipeline bucket switches.
    struct DrawBindingState {
        VkDescriptorSet viewSet = VK_NULL_HANDLE;

        VkPipelineLayout materialLayout = VK_NULL_HANDLE;
        MaterialHandle material = kInvalidMaterial;
        VkDescriptorSet digitalPanelSet = VK_NULL_HANDLE;

        VkPipelineLayout pushConstantLayout = VK_NULL_HANDLE;
        pbr::MeshPushConstantBlock pushConstants{};
        bool pushConstantsBound = false;

        VkBuffer instanceBuffer = VK_NULL_HANDLE;
        VkDeviceSize instanceOffset = 0;
        bool instanceBound = false;

        VkBuffer vertexBuffer = VK_NULL_HANDLE;
        VkDeviceSize vertexOffset = 0;
        bool vertexBound = false;

        VkBuffer indexBuffer = VK_NULL_HANDLE;
        bool indexBound = false;
    };

    struct RenderConfig {
        VkDescriptorSet viewSet = VK_NULL_HANDLE;
        std::span<const Drawable::Item> items;
        const FrameDrawIndex* drawIndex = nullptr;
        const FrameRenderPlan* plan = nullptr;
        VkExtent2D extent{0, 0};
        VkOffset2D offset{0, 0};
        MaterialLibrary* materialLibrary = nullptr;
        VkBuffer indirectBuffer = VK_NULL_HANDLE;
        VkDeviceSize indirectOffset = 0;
        OpaqueDrawPhase phase = OpaqueDrawPhase::Early;
        const math::vec4* frustumClipPlanes = nullptr;
        DrawBindingState* sharedBindingState = nullptr;
        bool setViewport = true;
        PipelineMode mode = PipelineMode::OpaqueSolid;
    };

    // Recipe authoring and preflight contracts
    struct RecipeRequest {
        MeshSurfacePass surface = MeshSurfacePass::Opaque;
        bool doubleSided = false;
        bool compact = false;
        bool waterVertex = false;
        bool reflectionClip = false;
    };
    struct RecipeEvidence {
        RecipeRequest request{};
        std::string vertexPath;
        std::string fragmentPath;
        GraphicsShaderContentIdentity shaders{};
        bool loadedIdentityVerified = false;
        bool replacementRequired = false;
        bool terrainLayers = false;
        bool coreMaterial = false;
        bool writeNormalGBuffer = false;
    };
    enum class RecipeReadiness : std::uint8_t { Ready, Pending, Refused };
    struct RecipePreparation {
        RecipeReadiness readiness = RecipeReadiness::Refused;
        std::vector<RecipeEvidence> recipes;
        std::uint32_t newPipelines = 0;
        bool contentChanged = false;
        std::string diagnostic;
    };
    static constexpr std::size_t kMaxPreparedRecipes = 24;
    static constexpr std::size_t kMaxLiteralReloadSlots = 112;

    // Cold candidates own all unpublished pipelines. Caller must externally
    // synchronize preparation, validation and publication with the owner.
    struct OpaqueSolidPreparationPlan {
        RecipePreparation preparation;
    private:
        friend class MeshPass;
        struct Slot {
            std::size_t key = 0;
            bool core = false;
            std::unique_ptr<vk::Pipeline> pipeline;
        };
        const MeshPass* owner = nullptr;
        std::uint64_t revision = 0;
        std::uint32_t lanes = 0;
        std::uint32_t rebuildBudget = 0;
        bool ready = false;
        std::vector<Slot> slots;
        OrdinaryOpaqueShaderArtifacts ordinaryArtifacts;
        MeshShaderArtifacts artifacts;
        std::unique_ptr<LiteralRegistry> registry;
    };

    struct LiteralReloadPlan {
        RecipePreparation preparation;
    private:
        friend class MeshPass;
        struct Slot {
            std::size_t key = 0;
            const vk::Pipeline* baseline = nullptr;
            GraphicsShaderContentIdentity shaders{};
        };
        const MeshPass* owner = nullptr;
        std::uint64_t revision = 0;
        std::vector<Slot> changedSlots;
    };

    MeshPass(vk::Context* ctx, const MeshPassConfig& cfg);
    ~MeshPass() override;

    // IRenderPass interface
    void prepare() override;
    void execute(const vk::FrameContext& fc) override;
    void cleanup() override;
    void validate(std::vector<std::string>& failures) const override;

    // Reconfiguration requires quiescent CPU users and retired GPU submissions.
    // The shared pipeline layout is construction-owned and may be borrowed by
    // other passes, so view and material set layouts cannot be changed here.
    void initialize(const PipelineConfig& pcfg);
    void render(VkCommandBuffer cmd, const RenderConfig& rcfg, DrawStats* stats = nullptr);
    void renderWater(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                     std::span<const Drawable::Item> items,
                     const FrameRenderPlan& plan,
                     const VkExtent2D& extent, const VkOffset2D& offset,
                     MaterialLibrary* materialLibrary, DrawStats* stats = nullptr);
    [[nodiscard]] bool hasWaterPipeline() const noexcept;
    [[nodiscard]] bool hasPipelineForMode(PipelineMode mode) const noexcept;
    [[nodiscard]] const vk::Pipeline* pipeline(PipelineMode mode = PipelineMode::OpaqueSolid) const noexcept;
    [[nodiscard]] const vk::Pipeline* pipelineForMode(PipelineMode mode) const noexcept;
    [[nodiscard]] VkPipelineLayout pipelineLayout() const noexcept { return m_sharedPipelineLayout; }
    [[nodiscard]] std::size_t opaquePipelineCount() const noexcept;
    [[nodiscard]] std::size_t selectedOpaqueAlphaMaskPipelineCount() const noexcept;
    [[nodiscard]] std::size_t selectedOpaqueSolidPipelineCount() const noexcept;
    // Published ordinary solid/mask family only; no file inspection or creation.
    [[nodiscard]] OrdinaryOpaqueShaderArtifacts ordinaryOpaqueShaderArtifacts() const;
    // Cold copy of all committed native pipelines in this MeshPass owner.
    [[nodiscard]] MeshShaderArtifacts shaderArtifacts() const;

    [[nodiscard]] RecipePreparation prepareRecipes(
        std::span<const RecipeRequest> requests, std::uint32_t maxNewPipelines);
    // Inspects retained identities of all current main-owner mesh families
    // sharing requested shader paths. The candidate and owner both borrow the
    // context; the owner must outlive the candidate and its staged pipelines.
    [[nodiscard]] OpaqueSolidPreparationPlan prepareOpaqueSolidRecipes(
        std::span<const RecipeRequest> requests, std::uint32_t maxNewPipelines,
        OpaqueSolidPreparationStrategy strategy) const;
    [[nodiscard]] bool canCommitOpaqueSolidRecipes(const OpaqueSolidPreparationPlan& plan) const noexcept;
    // Call only when canCommit succeeds at the same synchronized boundary;
    // a stale or invalid candidate terminates instead of partially publishing.
    void commitOpaqueSolidRecipes(OpaqueSolidPreparationPlan&& plan) noexcept;
    [[nodiscard]] std::uint32_t opaqueSolidRecipeLanes() const noexcept;
    [[nodiscard]] LiteralReloadPlan inspectLiteralReload() const;
    [[nodiscard]] std::unique_ptr<MeshPass> buildLiteralReload(
        const LiteralReloadPlan& plan) const;
    void swapLiteralReloadPipelines(MeshPass& candidate) noexcept;
    [[nodiscard]] std::uint64_t lateRecipeAdmissions() const noexcept { return m_lateRecipeAdmissions; }
    [[nodiscard]] bool reflectionSolidVertexClipAvailable() const noexcept;
    [[nodiscard]] std::uint32_t reflectionClipFallbackRecipes() const noexcept;

    void playbackPlanarReflection(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                                  std::span<const Drawable::Item> items,
                                  const VkExtent2D& extent, MaterialLibrary* materialLibrary, bool shadowsEnabled);

    void playbackOpaqueMainPass(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                                std::span<const Drawable::Item> items,
                                const FrameDrawIndex& drawIndex,
                                const FrameRenderPlan& plan,
                                const VkExtent2D& extent,
                                const VkOffset2D& offset,
                                MaterialLibrary* materialLibrary,
                                VkBuffer indirectBuffer = VK_NULL_HANDLE,
                                VkDeviceSize indirectOffset = 0,
                                OpaqueDrawPhase phase = OpaqueDrawPhase::Early,
                                const math::vec4* frustumClipPlanes = nullptr,
                                DrawBindingState* sharedBindingState = nullptr,
                                bool setViewport = true,
                                bool* guideCommandRecorded = nullptr,
                                const math::vec4* secondaryFrustumClipPlanes = nullptr);

    void playbackTranslucentMainPass(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                                     std::span<const Drawable::Item> items,
                                     const FrameDrawIndex& drawIndex,
                                     const FrameRenderPlan& plan,
                                     const math::mat4& viewMatrix,
                                     const VkExtent2D& extent,
                                     const VkOffset2D& offset,
                                     MaterialLibrary* materialLibrary,
                                     VkBuffer indirectBuffer = VK_NULL_HANDLE,
                                     VkDeviceSize indirectOffset = 0,
                                     const math::vec4* frustumClipPlanes = nullptr,
                                     DrawBindingState* sharedBindingState = nullptr,
                                     bool setViewport = true,
                                     bool planarReflectionAdmitted = false,
                                     const math::vec4* secondaryFrustumClipPlanes = nullptr);

    void recordIndexedDraws(VkCommandBuffer cmd,
                            std::span<const Drawable::Item> items,
                            std::span<const FrameDrawIndex::ItemIndex> itemIndices,
                            VkPipelineLayout pipelineLayout,
                            bool bindMaterial,
                            std::uint32_t shadowCascadeIdx,
                            std::uint32_t shadowMatrixSpace,
                            std::uint32_t extraFeatureFlags,
                            MaterialLibrary* materialLibrary,
                            VkBuffer indirectBuffer = VK_NULL_HANDLE,
                            VkDeviceSize indirectOffset = 0,
                            const math::vec4* frustumClipPlanes = nullptr,
                            const vk::Pipeline* deferredPipeline = nullptr,
                            VkDescriptorSet deferredViewSet = VK_NULL_HANDLE,
                            DrawBindingState* sharedBindingState = nullptr,
                            bool singleCascadeShadow = false);

    const vk::Pipeline* meshPipelineFor(MeshSurfacePass pass,
                                        bool doubleSided,
                                        const FrameRenderPlan& plan,
                                        bool isCompact = false,
                                        MaterialExecutionClass executionClass =
                                            MaterialExecutionClass::ExtendedPbr,
                                        bool waterVertex = false,
                                        bool rigid32Vertex = false,
                                        bool affine64Instance = false,
                                        bool domainArrayMaterial = false) const;

    void resetPerFrame(std::uint32_t frameSlot) noexcept {
        m_directIndirectFrameSlot = frameSlot;
        m_directIndirectCommandCursor = 0;
        m_directIndirectFrameActive = frameSlot < m_directIndirectRings.size();
    }

    // Dynamic-rendering pipelines bake both color and depth attachment formats. Build a
    // complete private replacement before publishing any member so a failed
    // constructor leaves the live mesh pipeline family untouched.
    bool preparePipelineFormats(VkFormat colorFormat, VkFormat depthFormat);
    void commitPreparedPipelineFormats() noexcept;
    void discardPreparedPipelineFormats() noexcept;
    [[nodiscard]] VkFormat colorFormat() const noexcept { return m_cfg.hdrFormat; }
    [[nodiscard]] VkFormat depthFormat() const noexcept { return m_cfg.depthFormat; }
    [[nodiscard]] TemporalDepthHistoryMode temporalDepthHistoryMode() const noexcept {
        return m_cfg.temporalDepthHistoryMode;
    }
    [[nodiscard]] RasterPipelineAttachments pipelineAttachments() const noexcept {
        return {m_cfg.hdrFormat, m_cfg.depthFormat, m_cfg.sampleCount,
                m_cfg.fragmentDensityMap, m_cfg.viewMask};
    }
    [[nodiscard]] RasterPipelineAttachments translucentPipelineAttachments() const noexcept {
        return {m_cfg.hdrFormat, m_cfg.depthFormat,
                m_cfg.singleSampleTranslucency ? VK_SAMPLE_COUNT_1_BIT : m_cfg.sampleCount,
                m_cfg.fragmentDensityMap,
                m_cfg.singleSampleTranslucency ? 0u : m_cfg.viewMask};
    }
    [[nodiscard]] bool directOutput() const noexcept { return m_cfg.directOutput; }
    [[nodiscard]] std::optional<pbr::TonemapCurve> directTonemapCurve() const noexcept {
        return m_cfg.directTonemapCurve;
    }
    [[nodiscard]] bool opaqueUnlitPipelinesAvailable() const noexcept {
        return m_cfg.directOutput && m_opaqueUnlit[0] && m_opaqueUnlit[1];
    }
    [[nodiscard]] bool texturedUnlitPipelinesAvailable() const noexcept {
        return m_cfg.directOutput && m_texturedUnlit[0] && m_texturedUnlit[1];
    }
    [[nodiscard]] bool digitalPanelPipelinesAvailable() const noexcept {
        return m_cfg.digitalPanelSetLayout &&
            m_digitalOpaque.get(m_cfg.writeNormalGBufferConstraint.value_or(false),false,false) &&
            m_digitalOpaque.get(m_cfg.writeNormalGBufferConstraint.value_or(false),false,true);
    }
    [[nodiscard]] bool analyticUnlitGuidesAvailable() const noexcept {
        return m_cfg.directOutput && m_cfg.inlineUnlitMaterials &&
               m_opaqueUnlitGuide[0] && m_opaqueUnlitGuide[1];
    }
    [[nodiscard]] bool translucentUnlitPipelinesAvailable() const noexcept {
        return m_cfg.directOutput && m_translucentUnlit[0] && m_translucentUnlit[1];
    }
    [[nodiscard]] bool rigid32DirectPipelinesAvailable() const noexcept {
        if (!m_cfg.directOutput || !m_cfg.rigid32VerticesEnabled) return false;
        if (!m_coreOpaqueRigid32[0] || !m_coreOpaqueRigid32[1] ||
            !m_extendedOpaqueRigid32[0] || !m_extendedOpaqueRigid32[1]) {
            return false;
        }
        if (m_cfg.opaqueAlphaMaskPipelines &&
            (!m_coreMaskedRigid32[0] || !m_coreMaskedRigid32[1] ||
             !m_extendedMaskedRigid32[0] || !m_extendedMaskedRigid32[1])) {
            return false;
        }
        return true;
    }
    [[nodiscard]] bool affine64DirectPipelinesAvailable() const noexcept {
        if (!m_cfg.directOutput || !m_cfg.rigid32VerticesEnabled) return false;
        for (std::size_t i = 0; i < 4u; ++i) {
            if (!m_coreOpaqueAffine64[i] || !m_extendedOpaqueAffine64[i]) return false;
            if (m_cfg.opaqueAlphaMaskPipelines &&
                (!m_coreMaskedAffine64[i] || !m_extendedMaskedAffine64[i])) {
                return false;
            }
        }
        return true;
    }
    [[nodiscard]] bool arrayMaterialDirectPipelinesAvailable() const noexcept {
        if (!affine64DirectPipelinesAvailable()) return false;
        for (std::size_t i = 0; i < 4u; ++i) {
            if (!m_coreOpaqueArrayAffine64[i]) return false;
        }
        return true;
    }
    [[nodiscard]] bool texturedUnlitArrayDirectPipelinesAvailable() const noexcept {
        if (!affine64DirectPipelinesAvailable() || !m_cfg.texturedUnlitMaterials) return false;
        for (std::size_t i = 0; i < 4u; ++i) {
            if (!m_texturedUnlitArrayAffine64[i]) return false;
        }
        return true;
    }

    bool translucentPipelinesAvailable() const {
        return m_translucentPipeline || m_translucentPipelineDoubleSided ||
               m_translucentPipelineHdrOnly || m_translucentPipelineHdrOnlyDoubleSided;
    }
    [[nodiscard]] bool waterVertexPipelineAvailable(bool alphaMask, bool doubleSided) const noexcept;

    [[nodiscard]] bool consumesLightClusters() const noexcept {
        return m_cfg.fullDirectLighting &&
               m_cfg.ambientProbe == MeshAmbientProbe::Stable;
    }

    [[nodiscard]] VkPipelineLayout sharedPipelineLayout() const noexcept {
        return m_sharedPipelineLayout;
    }
    // Maximum logical indexed-indirect batch admitted by both the actual
    // device's per-call limit and this owner's bounded recording policy.
    [[nodiscard]] std::uint32_t indirectDrawCountLimit() const noexcept;

private:
    void recordDrawIndexed(VkCommandBuffer cmd, std::uint32_t indices,
                          std::uint32_t instances, std::uint32_t firstIndex,
                          std::int32_t vertexOffset, std::uint32_t firstInstance);
    void recordDrawIndexedIndirect(VkCommandBuffer cmd, VkBuffer buffer,
                                  VkDeviceSize offset, std::uint32_t count, std::uint32_t stride);
    void recordIndirectCommands(VkCommandBuffer cmd, VkBuffer buffer,
                                VkDeviceSize offset, std::uint32_t count,
                                std::uint32_t stride, bool indexed);
    DrawCommandCounts m_drawCommandCounts{};
    bool m_captureDiagnostic = false;
    bool m_captureDiagnosticOpaque = false;
    bool m_captureDiagnosticProbe = false;
    bool m_captureDiagnosticProbeDraw = false;
    std::uint32_t m_captureDiagnosticPass = 0, m_captureDiagnosticDetail = 0;
    std::uint32_t m_captureDiagnosticDirect = 0, m_captureDiagnosticIndirect = 0;
    std::uint32_t m_captureDiagnosticBound = 0, m_captureDiagnosticSkipped = 0;
    enum class MaterialBinding : std::uint8_t { None, Descriptor, InlineUnlit };
    [[nodiscard]] MaterialBinding materialBindingForPipeline(
        const vk::Pipeline* pipeline) const noexcept;

    [[nodiscard]] bool bindItemDrawState(VkCommandBuffer cmd, const Drawable::Item& it,
                                         VkPipelineLayout pipelineLayout,
                                         MaterialBinding materialBinding,
                                         std::uint32_t shadowCascadeIdx,
                                         std::uint32_t shadowMatrixSpace,
                                         std::uint32_t extraFeatureFlags,
                                         MaterialLibrary* materialLibrary,
                                         DrawBindingState& bindingState,
                                         bool temporalMotion);

    bool recordItemDrawWithState(VkCommandBuffer cmd, const Drawable::Item& it,
                                 VkPipelineLayout pipelineLayout,
                                 MaterialBinding materialBinding,
                                 std::uint32_t shadowCascadeIdx,
                                 std::uint32_t shadowMatrixSpace,
                                 std::uint32_t extraFeatureFlags,
                                 MaterialLibrary* materialLibrary,
                                 DrawBindingState& bindingState,
                                 bool temporalMotion,
                                 VkBuffer indirectBuffer = VK_NULL_HANDLE,
                                 VkDeviceSize indirectOffset = 0);

    template <typename VisibilityPredicate>
    std::size_t tryRecordDirectCoalescedSpan(
        VkCommandBuffer cmd,
        std::span<const Drawable::Item> items,
        std::span<const FrameDrawIndex::ItemIndex> indices,
        std::size_t cursor,
        VkPipelineLayout pipelineLayout,
        MaterialBinding materialBinding,
        std::uint32_t shadowCascadeIdx,
        std::uint32_t shadowMatrixSpace,
        std::uint32_t extraFeatureFlags,
        MaterialLibrary* materialLibrary,
        DrawBindingState& bindingState,
        bool temporalMotion,
        bool multiDrawAvailable,
        std::uint32_t maxPacketDraws,
        const VisibilityPredicate& isCandidateVisible,
        bool* guideCommandRecorded = nullptr);

    struct OpaquePipelineFamily {
        static constexpr std::size_t kVariantCount = 8;
        std::array<std::unique_ptr<vk::Pipeline>, kVariantCount> variants;

        static constexpr std::size_t variantIndex(
                bool writeNormalGBuffer, bool compact, bool doubleSided) noexcept {
            return (writeNormalGBuffer ? 4u : 0u) |
                   (compact ? 2u : 0u) |
                   (doubleSided ? 1u : 0u);
        }

        [[nodiscard]] const vk::Pipeline* get(
                bool writeNormalGBuffer, bool compact, bool doubleSided) const noexcept {
            return variants[variantIndex(writeNormalGBuffer, compact, doubleSided)].get();
        }
    };

    struct PipelineGeneration {
        VkFormat colorFormat = VK_FORMAT_UNDEFINED;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        OrdinaryOpaqueShaderArtifacts ordinaryOpaqueArtifacts;
        MeshShaderArtifacts shaderArtifacts;
        OpaquePipelineFamily extendedOpaque;
        OpaquePipelineFamily coreOpaque;
        OpaquePipelineFamily extendedMasked;
        OpaquePipelineFamily coreMasked;
        OpaquePipelineFamily implicitOpaque;
        OpaquePipelineFamily digitalOpaque;
        // Direct output unlit families, indexed by doubleSided (and rigid32 bit 1 for affine64).
        std::array<std::unique_ptr<vk::Pipeline>, 2> opaqueUnlit;
        std::array<std::unique_ptr<vk::Pipeline>, 2> opaqueUnlitRigid32;
        std::array<std::unique_ptr<vk::Pipeline>, 4> opaqueUnlitAffine64;
        std::array<std::unique_ptr<vk::Pipeline>, 2> opaqueUnlitCompact;
        std::array<std::unique_ptr<vk::Pipeline>, 2> opaqueUnlitGuide;
        std::array<std::unique_ptr<vk::Pipeline>, 2> texturedUnlit;
        std::array<std::unique_ptr<vk::Pipeline>, 2> texturedUnlitRigid32;
        std::array<std::unique_ptr<vk::Pipeline>, 4> texturedUnlitAffine64;
        std::array<std::unique_ptr<vk::Pipeline>, 4> texturedUnlitArrayAffine64;
        std::array<std::unique_ptr<vk::Pipeline>, 2> texturedUnlitCompact;
        std::array<std::unique_ptr<vk::Pipeline>, 2> translucentUnlit;
        std::array<std::unique_ptr<vk::Pipeline>, 2> coreOpaqueRigid32;
        std::array<std::unique_ptr<vk::Pipeline>, 2> extendedOpaqueRigid32;
        std::array<std::unique_ptr<vk::Pipeline>, 2> coreMaskedRigid32;
        std::array<std::unique_ptr<vk::Pipeline>, 2> extendedMaskedRigid32;
        std::array<std::unique_ptr<vk::Pipeline>, 4> coreOpaqueAffine64;
        std::array<std::unique_ptr<vk::Pipeline>, 4> extendedOpaqueAffine64;
        std::array<std::unique_ptr<vk::Pipeline>, 4> coreMaskedAffine64;
        std::array<std::unique_ptr<vk::Pipeline>, 4> extendedMaskedAffine64;
        std::array<std::unique_ptr<vk::Pipeline>, 4> coreOpaqueArrayAffine64;
        std::unique_ptr<vk::Pipeline> translucentPipeline;
        std::unique_ptr<vk::Pipeline> translucentPipelineDoubleSided;
        std::unique_ptr<vk::Pipeline> translucentPipelineHdrOnly;
        std::unique_ptr<vk::Pipeline> translucentPipelineHdrOnlyDoubleSided;
        std::array<std::unique_ptr<vk::Pipeline>, 4> translucentMasked;
        // normal attachment × alpha mask × sidedness.
        std::array<std::unique_ptr<vk::Pipeline>, 8> waterVertex;
        std::array<std::unique_ptr<vk::Pipeline>, 4> reflectionSolid;
        std::array<std::unique_ptr<vk::Pipeline>, 2> reflectionFallback;
        std::array<bool, 4> reflectionClipFailed{};
        std::unique_ptr<LiteralRegistry> literalRegistry;
    };

    MeshPass(vk::Context* ctx, const MeshPassConfig& cfg, VkPipelineLayout borrowedLayout);
    [[nodiscard]] std::unique_ptr<vk::Pipeline> createTrackedPipeline(
        vk::Pipeline::CreateInfo info, LiteralRegistry* registry) const;
    [[nodiscard]] std::unique_ptr<vk::Pipeline> createArtifactPipeline(
        vk::Pipeline::CreateInfo info, LiteralRegistry* registry, MeshShaderArtifacts& artifacts,
        OrdinaryOpaqueShaderArtifacts* ordinaryArtifacts = nullptr) const;
    [[nodiscard]] std::unique_ptr<vk::Pipeline>* findPipelineSlot(
        const vk::Pipeline* pipeline) noexcept;
    [[nodiscard]] RecipeRequest requestForPipeline(const vk::Pipeline* pipeline) const noexcept;
    [[nodiscard]] static bool admitsOpaquePipelineVariant(
        const MeshPassConfig& cfg, std::size_t key, bool alphaMask, bool implicit) noexcept;
    [[nodiscard]] vk::Pipeline::CreateInfo opaquePipelineCreateInfo(
        const MeshPassConfig& cfg, VkFormat colorFormat, VkFormat depthFormat, bool coreMaterial, bool alphaMask,
        bool implicit, bool writeNormalGBuffer, bool compact, bool doubleSided,
        const VkSpecializationInfo& specialization) const;
    [[nodiscard]] OpaquePipelineFamily buildOpaquePipelineFamily(
        const MeshPassConfig& cfg, VkFormat colorFormat, VkFormat depthFormat, bool coreMaterial,
        bool alphaMask, bool implicit, LiteralRegistry* registry,
        MeshShaderArtifacts& artifacts, OrdinaryOpaqueShaderArtifacts* ordinaryArtifacts = nullptr) const;
    [[nodiscard]] PipelineGeneration buildPipelineGeneration(
        const MeshPassConfig& cfg, VkFormat colorFormat, VkFormat depthFormat) const;
    void buildDirectSpecializedPipelines(
        PipelineGeneration& generation, const MeshPassConfig& cfg,
        VkFormat colorFormat, VkFormat depthFormat,
        VkSampleCountFlagBits translucentSamples) const;
    void publishPipelineGeneration(PipelineGeneration&& generation) noexcept;
    const vk::Pipeline* reflectionSolidPipelineFor(bool doubleSided, bool compact) const;

    vk::Context* m_ctx = nullptr;
    MeshPassConfig m_cfg;
    OrdinaryOpaqueShaderArtifacts m_ordinaryOpaqueArtifacts;
    MeshShaderArtifacts m_shaderArtifacts;
    VkPipelineLayout m_sharedPipelineLayout = VK_NULL_HANDLE;
    bool m_ownsSharedPipelineLayout = true;
    std::unique_ptr<LiteralRegistry> m_literalRegistry;
    std::uint64_t m_literalRegistryRevision = 1;
    struct LiteralCandidateSlot {
        std::size_t key = 0;
        const vk::Pipeline* baseline = nullptr;
        std::unique_ptr<vk::Pipeline> pipeline;
    };
    std::vector<LiteralCandidateSlot> m_literalCandidateSlots;

    OpaquePipelineFamily m_extendedOpaque;
    OpaquePipelineFamily m_coreOpaque;
    OpaquePipelineFamily m_extendedMasked;
    OpaquePipelineFamily m_coreMasked;
    OpaquePipelineFamily m_implicitOpaque;
    OpaquePipelineFamily m_digitalOpaque;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_opaqueUnlit;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_opaqueUnlitRigid32;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_opaqueUnlitAffine64;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_opaqueUnlitCompact;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_opaqueUnlitGuide;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_texturedUnlit;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_texturedUnlitRigid32;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_texturedUnlitAffine64;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_texturedUnlitArrayAffine64;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_texturedUnlitCompact;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_translucentUnlit;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_coreOpaqueRigid32;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_extendedOpaqueRigid32;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_coreMaskedRigid32;
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_extendedMaskedRigid32;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_coreOpaqueAffine64;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_extendedOpaqueAffine64;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_coreMaskedAffine64;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_extendedMaskedAffine64;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_coreOpaqueArrayAffine64;

    struct DirectIndirectRing {
        std::unique_ptr<vk::Buffer> buffer;
        std::uint32_t capacityCommands = 0;
    };
    std::vector<DirectIndirectRing> m_directIndirectRings;
    std::vector<VkDrawIndexedIndirectCommand> m_directIndirectScratch;
    std::uint32_t m_directIndirectFrameSlot = 0;
    std::uint32_t m_directIndirectCommandCursor = 0;
    bool m_directIndirectFrameActive = false;

    std::unique_ptr<vk::Pipeline> m_translucentPipeline;
    std::unique_ptr<vk::Pipeline> m_translucentPipelineDoubleSided;
    std::unique_ptr<vk::Pipeline> m_translucentPipelineHdrOnly;
    std::unique_ptr<vk::Pipeline> m_translucentPipelineHdrOnlyDoubleSided;
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_translucentMasked;

    mutable std::array<std::unique_ptr<vk::Pipeline>, 4> m_reflectionSolidPipelines{};
    std::array<std::unique_ptr<vk::Pipeline>, 2> m_reflectionFallbackPipelines{};
    mutable std::array<bool, 4> m_reflectionClipRecipeFailed{};
    std::array<std::unique_ptr<vk::Pipeline>, 8> m_waterVertexPipelines{};
    mutable std::uint64_t m_lateRecipeAdmissions = 0;
    bool m_reloadLocked = false;

    struct TranslucentSortEntry {
        std::uint32_t itemIndex = 0;
        float depth = 0.0f;
    };

    std::vector<TranslucentSortEntry> m_translucentOrderScratch;
    std::unique_ptr<PipelineGeneration> m_preparedPipelineGeneration;
};

} // namespace mgfx
