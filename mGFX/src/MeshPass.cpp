#include "MeshPass.h"
#include "MeshDrawCoalescing.h"
#include "MeshIndirectDraw.h"
#include "mgfx/vk/FrameTiming.h"
#include "FragmentOutputSpecialization.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/DrawCapacity.h"
#include "mgfx/IndirectDrawBatches.h"
#include "mgfx/MeshShaderRecipe.h"
#include "TemporalDepthFormats.h"
#include "mgfx/TemporalMotionContract.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/UnlitMaterialPush.h"
#include "mgfx/vk/ShaderVariant.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>
#ifdef __ANDROID__
#include <android/log.h>
#endif

#ifndef MGFX_ENABLE_IMPLICIT_GBUFFER
#define MGFX_ENABLE_IMPLICIT_GBUFFER 0
#endif

namespace mgfx {

namespace {

void logMeshCapture(const char* format, ...) {
    va_list args;
    va_start(args, format);
#ifdef __ANDROID__
    __android_log_vprint(ANDROID_LOG_INFO, "mgfx-xr-mesh", format, args);
#else
    std::vfprintf(stdout, format, args);
#endif
    va_end(args);
}

bool terrainSpecialized(const VkSpecializationInfo& info) noexcept {
    for (std::uint32_t i = 0; i < info.mapEntryCount; ++i) {
        const auto& entry = info.pMapEntries[i];
        if (entry.constantID != 2u || entry.size != sizeof(VkBool32) ||
            entry.offset > info.dataSize || entry.size > info.dataSize - entry.offset)
            continue;
        VkBool32 enabled = VK_FALSE;
        std::memcpy(&enabled, static_cast<const std::byte*>(info.pData) + entry.offset, sizeof(enabled));
        return enabled != VK_FALSE;
    }
    return false;
}

enum class MeshPipelineVariant : std::uint8_t {
    OpaqueSingleSided,
    OpaqueDoubleSided,
    TranslucentSingleSided,
    TranslucentDoubleSided,
};

[[nodiscard]] constexpr std::uint32_t admittedSceneReadFlags(
        bool translucent, std::uint32_t admitted) noexcept {
    return translucent ? (admitted & (pbr::kFeatureFlagPlanarReflection |
                                       pbr::kFeatureFlagRefraction)) : 0u;
}

using detail::canShareDirectIndexRun;
using detail::canShareDirectInstanceRun;
using detail::canShareDirectMultiDrawState;
using detail::canShareOpaqueIndirectPacket;
using detail::effectiveFirstIndex;
using detail::effectiveVertexOffset;
using detail::sameBoundMeshBuffers;
using detail::sameMat4Exact;
using detail::sameMeshPushConstantsExact;
using detail::sameTemporalPredecessor;
using detail::sameVec4Exact;
using detail::shouldSkipOuterCascadeSmallCaster;

vk::Pipeline::CreateInfo makeMeshPipelineCreateInfo(
        VkFormat hdrFormat,
        VkFormat depthFormat,
        VkDescriptorSetLayout viewSetLayout,
        VkDescriptorSetLayout materialSetLayout,
        MeshPipelineVariant variant,
        bool writeNormalGBuffer,
        bool isCompact,
        MeshAmbientProbe ambientProbe,
        const VkSpecializationInfo& fragmentSpecialization,
        bool coreMaterial = false,
        bool fullDirectLighting = false,
        VkPipelineLayout sharedLayout = VK_NULL_HANDLE,
        VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT,
        bool directOutput = false,
        bool fragmentDensityMap = false,
        bool alphaMask = false,
        bool implicit = false,
        bool writeVelocity = false,
        bool waterVertex = false,
        bool reflectionVertexClip = false,
        bool reflectionFragmentClip = false,
        TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled,
        bool rigid32Vertex = false,
        bool affine64Instance = false,
        bool arrayMaterial = false) {
    const bool translucent =
        variant == MeshPipelineVariant::TranslucentSingleSided ||
        variant == MeshPipelineVariant::TranslucentDoubleSided;
    const bool doubleSided =
        variant == MeshPipelineVariant::OpaqueDoubleSided ||
        variant == MeshPipelineVariant::TranslucentDoubleSided;
    MeshShaderRecipe recipe;
    recipe.writeNormalGBuffer = writeNormalGBuffer;
    recipe.writeVelocity = writeVelocity;
    recipe.compact = isCompact;
    recipe.ambientProbe = ambientProbe;
    recipe.coreMaterial = coreMaterial;
    recipe.fullDirectLighting = fullDirectLighting;
    recipe.directOutput = directOutput;
    recipe.alphaMask = alphaMask;
    recipe.implicit = implicit;
    recipe.waterVertex = waterVertex;
    recipe.rigid32Vertex = rigid32Vertex;
    recipe.affine64Instance = affine64Instance;
    recipe.arrayMaterial = arrayMaterial;
    recipe.reflectionVertexClip = reflectionVertexClip;
    recipe.reflectionFragmentClip = reflectionFragmentClip;
    recipe.temporalDepthHistoryMode = temporalDepthHistoryMode;
    auto modules = meshShaderModules(recipe);

    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath = std::move(modules.vertex);
    pci.vertexInput = waterVertex ? vk::waterVertexInputDescription()
                    : affine64Instance ? vk::affine64VertexInputDescription(rigid32Vertex)
                    : rigid32Vertex ? vk::rigid32VertexInputDescription()
                    : isCompact ? vk::compactVertexInputDescription()
                                : vk::vertexInputDescription();
    pci.fragmentShaderPath = std::move(modules.fragment);
    pci.colorFormat        = hdrFormat;
    if (writeNormalGBuffer) {
        pci.additionalColorFormats.push_back(hdrFormat);
        if (writeVelocity) {
            pci.additionalColorFormats.push_back(temporalVelocityFormat(temporalDepthHistoryMode));
            if (separateTemporalExpectedDepth(temporalDepthHistoryMode))
                pci.additionalColorFormats.push_back(VK_FORMAT_R32_SFLOAT);
        }
    }
    pci.depthFormat        = depthFormat;
    pci.rasterizationSamples = sampleCount;
    pci.fragmentDensityMapAttachment = fragmentDensityMap;
    pci.pushConstantSize   = sizeof(pbr::MeshPushConstantBlock);
    pci.setLayouts         = { viewSetLayout, materialSetLayout };
    pci.sharedLayout       = sharedLayout;
    pci.cullMode           = doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    if (reflectionVertexClip && !doubleSided) pci.cullMode = VK_CULL_MODE_FRONT_BIT;
    if (reflectionFragmentClip) pci.cullMode = VK_CULL_MODE_NONE;

    // Caller-owned data keeps coverageID0 and optional direct curveID1 together.
    // The caller consumes this CreateInfo in a synchronous Pipeline constructor
    // before its specialization info/data leave scope.
    pci.fragmentSpecializationInfo = implicit ? nullptr : &fragmentSpecialization;

    if (translucent) {
        pci.maskAdditionalAttachmentsForBlend = writeNormalGBuffer;
        pci.depthTest  = true;
        pci.depthWrite = false;
        pci.alphaBlend = true;
        pci.accumulateAlphaCoverage = true;
    }

    return pci;
}

vk::Pipeline::CreateInfo makeOpaqueUnlitPipelineCreateInfo(
        VkFormat colorFormat, VkFormat depthFormat,
        VkDescriptorSetLayout viewSetLayout, VkDescriptorSetLayout materialSetLayout,
        VkPipelineLayout sharedLayout, VkSampleCountFlagBits sampleCount,
        bool doubleSided, const VkSpecializationInfo& fragmentSpecialization,
        bool fragmentDensityMap = false, bool inlineMaterial = false,
        bool textured = false, bool rigid32Vertex = false,
        bool affine64Instance = false, bool compactInstance = false,
        bool domainArray = false) {
    if (compactInstance) inlineMaterial = false;
    const bool useDomainArray = domainArray && textured && affine64Instance && !compactInstance;
    std::vector<std::pair<std::string, std::string>> defines;
    if (!textured && inlineMaterial) {
        defines.emplace_back("MGFX_INLINE_UNLIT_MATERIAL", "1");
    }
    if (rigid32Vertex) {
        defines.emplace_back("MGFX_MESH_RIGID32", "1");
    }
    if (affine64Instance) {
        defines.emplace_back("MGFX_MESH_AFFINE64", "1");
    }
    if (compactInstance) {
        defines.emplace_back("MGFX_MESH_COMPACT_INSTANCE", "1");
    }
    if (useDomainArray) {
        defines.emplace_back("MGFX_MESH_DOMAIN_ARRAY", "1");
    }
    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath = vk::shaderVariantPath(
        textured ? "shaders/mesh_opaque_unlit_textured.vert"
                 : "shaders/mesh_opaque_unlit.vert",
        std::move(defines));
    pci.fragmentShaderPath = useDomainArray
        ? vk::shaderVariantPath("shaders/mesh_opaque_unlit_textured.frag",
                                {{"MGFX_MESH_DOMAIN_ARRAY", "1"}})
        : (textured
            ? "shaders/mesh_opaque_unlit_textured.frag.spv"
            : (inlineMaterial ? "shaders/mesh_opaque_unlit_inline.frag.spv"
                              : "shaders/mesh_opaque_unlit.frag.spv"));
    pci.vertexInput = affine64Instance
        ? vk::affine64VertexInputDescription(rigid32Vertex)
        : (rigid32Vertex
            ? vk::rigid32VertexInputDescription()
            : (compactInstance ? vk::compactVertexInputDescription()
                               : vk::vertexInputDescription()));
    std::erase_if(pci.vertexInput.attributes, [&](const auto& attribute) {
        const auto loc = attribute.location;
        if (loc == 0u || loc == 3u) return false;
        if (textured && loc == 2u) return false;
        if (compactInstance) return loc < 5u || loc > 8u;
        if (affine64Instance) {
            return (loc < 5u || loc > 7u) && !(useDomainArray && loc == 8u) &&
                   loc != 9u && loc != 10u;
        }
        return loc < 5u || loc > 10u;
    });
    pci.colorFormat = colorFormat;
    pci.depthFormat = depthFormat;
    pci.rasterizationSamples = sampleCount;
    pci.fragmentDensityMapAttachment = fragmentDensityMap;
    pci.pushConstantSize = sizeof(pbr::MeshPushConstantBlock);
    pci.setLayouts = {viewSetLayout, materialSetLayout};
    pci.sharedLayout = sharedLayout;
    pci.cullMode = doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    pci.fragmentSpecializationInfo = &fragmentSpecialization;
    // Full opaque coverage is literal in this dedicated fragment entry.
    // Existing mesh.frag retains its independent coverage specialization ID0.
    return pci;
}

vk::Pipeline::CreateInfo makeTranslucentUnlitPipelineCreateInfo(
        VkFormat colorFormat, VkFormat depthFormat,
        VkDescriptorSetLayout viewSetLayout, VkDescriptorSetLayout materialSetLayout,
        VkPipelineLayout sharedLayout, VkSampleCountFlagBits sampleCount,
        bool doubleSided, const VkSpecializationInfo& fragmentSpecialization,
        bool fragmentDensityMap = false, bool inlineMaterial = false) {
    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath = inlineMaterial
        ? vk::shaderVariantPath("shaders/mesh_translucent_unlit.vert", {{"MGFX_INLINE_UNLIT_MATERIAL", "1"}})
        : "shaders/mesh_translucent_unlit.vert.spv";
    pci.fragmentShaderPath = inlineMaterial
        ? "shaders/mesh_translucent_unlit_inline.frag.spv"
        : "shaders/mesh_translucent_unlit.frag.spv";
    pci.vertexInput = vk::opaqueUnlitVertexInputDescription();
    pci.colorFormat = colorFormat;
    pci.depthFormat = depthFormat;
    pci.rasterizationSamples = sampleCount;
    pci.fragmentDensityMapAttachment = fragmentDensityMap;
    pci.pushConstantSize = sizeof(pbr::MeshPushConstantBlock);
    pci.setLayouts = {viewSetLayout, materialSetLayout};
    pci.sharedLayout = sharedLayout;
    pci.cullMode = doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    pci.fragmentSpecializationInfo = &fragmentSpecialization;
    pci.depthTest = true;
    pci.depthWrite = false;
    pci.alphaBlend = true;
    pci.accumulateAlphaCoverage = true;
    return pci;
}

struct DirectMeshPipelineOptions {
    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    const MeshPassConfig* cfg = nullptr;
    VkPipelineLayout sharedLayout = VK_NULL_HANDLE;
    const VkSpecializationInfo* specialization = nullptr;
    MeshPipelineVariant variant = MeshPipelineVariant::OpaqueSingleSided;
    bool coreMaterial = false;
    bool alphaMask = false;
    bool rigid32Vertex = false;
    bool affine64Instance = false;
    bool arrayMaterial = false;
};

[[nodiscard]] vk::Pipeline::CreateInfo makeDirectRigidOrAffinePipelineCreateInfo(
        const DirectMeshPipelineOptions& opts) {
    const MeshPassConfig& cfg = *opts.cfg;
    return makeMeshPipelineCreateInfo(
        opts.colorFormat, opts.depthFormat,
        cfg.viewSetLayout, cfg.materialSetLayout,
        opts.variant, false, false, cfg.ambientProbe, *opts.specialization,
        opts.coreMaterial, cfg.fullDirectLighting, opts.sharedLayout,
        cfg.sampleCount, true, cfg.fragmentDensityMap,
        opts.alphaMask, false, false, false, false, false,
        cfg.temporalDepthHistoryMode, opts.rigid32Vertex,
        opts.affine64Instance, opts.arrayMaterial);
}

} // namespace

namespace {
void validateOpaqueSolidSelection(const MeshPassConfig& cfg) {
    if (!cfg.opaqueSolidRecipeSelection) return;
    if (cfg.planarReflectionOnly)
        throw std::invalid_argument("opaque solid selection does not support planar reflection passes");
    if (cfg.directOutput && cfg.writeNormalGBufferConstraint.value_or(false))
        throw std::invalid_argument("opaque solid selection requires an HDR-only direct output plan");
    const std::uint32_t layouts = cfg.directOutput || cfg.writeNormalGBufferConstraint.has_value() ? 1u : 2u;
    const auto assessment = assessOpaqueSolidRecipes(*cfg.opaqueSolidRecipeSelection,
        cfg.compactInstancePipelines, layouts);
    if (assessment.status == MeshRecipeStatus::Refused)
        throw std::invalid_argument("invalid or unsupported opaque solid construction selection");
    if (assessment.status == MeshRecipeStatus::Pending)
        throw std::invalid_argument("opaque solid construction selection exceeds pipeline budget");
}

void validateOpaqueAlphaMaskSelection(const MeshPassConfig& cfg) {
    if (!cfg.opaqueAlphaMaskRecipeSelection) return;
    if (cfg.planarReflectionOnly)
        throw std::invalid_argument("opaque alpha mask selection does not support planar reflection passes");
    if (cfg.directOutput && cfg.writeNormalGBufferConstraint.value_or(false))
        throw std::invalid_argument("opaque alpha mask selection requires an HDR-only direct output plan");
    const std::uint32_t layouts = cfg.directOutput || cfg.writeNormalGBufferConstraint.has_value() ? 1u : 2u;
    const auto assessment = assessOpaqueAlphaMaskRecipes(*cfg.opaqueAlphaMaskRecipeSelection,
        cfg.compactInstancePipelines, cfg.opaqueAlphaMaskPipelines, layouts);
    if (assessment.status == MeshRecipeStatus::Refused)
        throw std::invalid_argument("invalid or unsupported opaque alpha mask construction selection");
    if (assessment.status == MeshRecipeStatus::Pending)
        throw std::invalid_argument("opaque alpha mask construction selection exceeds pipeline budget");
}
} // namespace

MeshPass::MeshPass(vk::Context* ctx, const MeshPassConfig& cfg)
    : m_ctx(ctx), m_cfg(cfg) {
    validateOpaqueSolidSelection(m_cfg);
    validateOpaqueAlphaMaskSelection(m_cfg);
    m_drawCommandCounts.known = vk::frameTimingDiagnosticsEnabled();
    m_translucentOrderScratch.reserve(cfg.maxDrawItemsPerFrame);
    m_directIndirectScratch.reserve(cfg.maxDrawItemsPerFrame);
    if (m_ctx && m_ctx->device().logical() != VK_NULL_HANDLE) {
        const std::array<VkDescriptorSetLayout, 3> setLayouts = {
            m_cfg.viewSetLayout, m_cfg.materialSetLayout, m_cfg.digitalPanelSetLayout
        };
        m_sharedPipelineLayout = vk::createPipelineLayout(
            m_ctx->device().logical(),
            std::span(setLayouts.data(),m_cfg.digitalPanelSetLayout?3u:2u),
            sizeof(pbr::MeshPushConstantBlock),
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        if (cfg.directOutput && !cfg.planarReflectionOnly &&
            cfg.framesInFlight > 0u && cfg.maxDrawItemsPerFrame > 0u &&
            m_ctx->device().supportsMultiDrawIndirect()) {
            const std::uint32_t ringCommands = 4u * cfg.maxDrawItemsPerFrame;
            const VkDeviceSize ringBytes =
                static_cast<VkDeviceSize>(ringCommands) * sizeof(VkDrawIndexedIndirectCommand);
            m_directIndirectRings.resize(cfg.framesInFlight);
            for (auto& ring : m_directIndirectRings) {
                ring.buffer = std::make_unique<vk::Buffer>(
                    *m_ctx, ringBytes, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                    vk::BufferLocation::HostVisible);
                ring.capacityCommands = ringCommands;
            }
        }
    }
    try {
        auto generation = buildPipelineGeneration(cfg, cfg.hdrFormat, cfg.depthFormat);
        publishPipelineGeneration(std::move(generation));
    } catch (...) {
        if (m_sharedPipelineLayout != VK_NULL_HANDLE &&
            m_ctx && m_ctx->device().logical() != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(m_ctx->device().logical(),
                                    m_sharedPipelineLayout, nullptr);
            m_sharedPipelineLayout = VK_NULL_HANDLE;
        }
        throw;
    }
}

MeshPass::MeshPass(vk::Context* ctx, const MeshPassConfig& cfg, VkPipelineLayout borrowedLayout)
    : m_ctx(ctx), m_cfg(cfg), m_sharedPipelineLayout(borrowedLayout),
      m_ownsSharedPipelineLayout(false) {}

MeshPass::~MeshPass() {
    m_literalCandidateSlots.clear();
    m_preparedPipelineGeneration.reset();
    m_reflectionSolidPipelines = {};
    m_reflectionFallbackPipelines = {};
    m_translucentMasked = {};
    m_waterVertexPipelines = {};
    m_implicitOpaque = {};
    m_coreMasked = {};
    m_extendedMasked = {};
    m_translucentPipelineHdrOnlyDoubleSided.reset();
    m_translucentPipelineHdrOnly.reset();
    m_translucentPipelineDoubleSided.reset();
    m_translucentPipeline.reset();
    m_translucentUnlit = {};
    m_opaqueUnlit = {};
    m_opaqueUnlitGuide = {};
    m_texturedUnlit = {};
    m_texturedUnlitRigid32 = {};
    m_texturedUnlitAffine64 = {};
    m_texturedUnlitArrayAffine64 = {};
    m_texturedUnlitCompact = {};
    m_coreOpaqueRigid32 = {};
    m_extendedOpaqueRigid32 = {};
    m_coreMaskedRigid32 = {};
    m_extendedMaskedRigid32 = {};
    m_coreOpaqueAffine64 = {};
    m_extendedOpaqueAffine64 = {};
    m_coreMaskedAffine64 = {};
    m_extendedMaskedAffine64 = {};
    m_coreOpaqueArrayAffine64 = {};
    m_directIndirectRings.clear();
    m_coreOpaque = {};
    m_digitalOpaque = {};
    m_extendedOpaque = {};
    if (m_ownsSharedPipelineLayout && m_sharedPipelineLayout != VK_NULL_HANDLE &&
        m_ctx && m_ctx->device().logical() != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_ctx->device().logical(),
                                m_sharedPipelineLayout, nullptr);
        m_sharedPipelineLayout = VK_NULL_HANDLE;
    }
}

std::unique_ptr<vk::Pipeline> MeshPass::createTrackedPipeline(
        vk::Pipeline::CreateInfo info, LiteralRegistry* registry) const {
    if (!registry) return std::make_unique<vk::Pipeline>(*m_ctx, info);
    if ((!m_cfg.allowColdSolidPreparation || m_cfg.allowLiteralReload) &&
        registry->size() >= kMaxLiteralReloadSlots)
        throw std::length_error("mesh literal registry exceeds finite slot capacity");
    info.retainShaderContentIdentity = true;
    info.retainShaderWords = m_cfg.allowLiteralReload;
    info.maxShaderBytes = m_cfg.allowColdSolidPreparation && !m_cfg.allowLiteralReload
        ? vk::kShaderInspectionMaxBytes : 1024u * 1024u;
    // Format-only replacement must reproduce the accepted authored modules.
    // Reading a changed on-disk artifact here would bypass literal admission.
    if (m_cfg.allowLiteralReload && m_literalRegistry) {
        const auto accepted = std::find_if(m_literalRegistry->begin(), m_literalRegistry->end(),
            [&info](const LiteralRecipe& recipe) {
                return recipe.info.vertexShaderPath == info.vertexShaderPath &&
                       recipe.info.fragmentShaderPath == info.fragmentShaderPath;
            });
        if (accepted == m_literalRegistry->end() || !accepted->pipeline ||
            !accepted->pipeline->hasAuthoringBaseline())
            throw std::runtime_error("mesh format rebuild has no accepted shader baseline");
        info.authoringBaseline = accepted->pipeline;
        info.expectedShaderContentIdentity = accepted->pipeline->shaderContentIdentity();
    }
    LiteralRecipe recipe{};
    recipe.info = info;
    if (const auto* specialization = info.fragmentSpecializationInfo) {
        recipe.terrainLayers = terrainSpecialized(*specialization);
        if (specialization->mapEntryCount) {
            recipe.specializationEntries.assign(specialization->pMapEntries,
                specialization->pMapEntries + specialization->mapEntryCount);
        }
        if (specialization->dataSize) {
            const auto* bytes = static_cast<const std::byte*>(specialization->pData);
            recipe.specializationData.assign(bytes, bytes + specialization->dataSize);
        }
    }
    recipe.info.fragmentSpecializationInfo = nullptr;
    // The borrowed baseline is needed only during this synchronous creation.
    recipe.info.authoringBaseline = nullptr;
    recipe.info.expectedShaderContentIdentity = {};
    auto pipeline = std::make_unique<vk::Pipeline>(*m_ctx, info);
    const auto same = [](const ShaderModuleContentIdentity& a, const ShaderModuleContentIdentity& b) {
        return a.valid() && b.valid() && a.byteCount == b.byteCount && a.sha256 == b.sha256;
    };
    const auto& identity = pipeline->shaderContentIdentity();
    for (const auto& previous : *registry) {
        const auto& previousIdentity = previous.pipeline->shaderContentIdentity();
        if ((previous.info.vertexShaderPath == info.vertexShaderPath &&
             !same(previousIdentity.vertex, identity.vertex)) ||
            (previous.info.fragmentShaderPath == info.fragmentShaderPath &&
             !same(previousIdentity.fragment, identity.fragment)))
            throw std::runtime_error("mesh shader changed during generation construction");
    }
    recipe.pipeline = pipeline.get();
    registry->push_back(std::move(recipe));
    return pipeline;
}

std::unique_ptr<vk::Pipeline> MeshPass::createArtifactPipeline(
        vk::Pipeline::CreateInfo info, LiteralRegistry* registry, MeshShaderArtifacts& artifacts,
        OrdinaryOpaqueShaderArtifacts* ordinaryArtifacts) const {
    const auto previousPaths = artifacts.paths.size();
    const auto previousOrdinaryPaths = ordinaryArtifacts ? ordinaryArtifacts->paths.size() : 0;
    try {
        // Stage before native creation: after a registry entry is committed,
        // recording must not throw and leave it pointing at a destroyed pipeline.
        artifacts.paths.push_back(info.vertexShaderPath);
        artifacts.paths.push_back(info.fragmentShaderPath);
        if (ordinaryArtifacts) {
            ordinaryArtifacts->paths.push_back(info.vertexShaderPath);
            ordinaryArtifacts->paths.push_back(info.fragmentShaderPath);
        }
        auto pipeline = createTrackedPipeline(std::move(info), registry);
        ++artifacts.pipelineCount;
        if (ordinaryArtifacts) ++ordinaryArtifacts->pipelineCount;
        return pipeline;
    } catch (...) {
        while (artifacts.paths.size() > previousPaths) artifacts.paths.pop_back();
        if (ordinaryArtifacts) {
            while (ordinaryArtifacts->paths.size() > previousOrdinaryPaths)
                ordinaryArtifacts->paths.pop_back();
        }
        throw;
    }
}

// ---------------------------------------------------------------------------
// [EDUCATIONAL: Attachment-Scoped Pipelines and Finite Material Families]
//
// A Vulkan dynamic-rendering graphics pipeline bakes the exact attachment
// format signature (`VkPipelineRenderingCreateInfo`), vertex attribute ABI
// (`InstanceData` vs `CompactInstanceData`), face-culling mode and shader family.
//
// Each opaque family uses fixed slots indexed by attachment layout, instance
// ABI, and cull mode. The construction-owned attachment plan and instance ABI
// selection determine which slots are built. Optional material and surface
// families change the total count; omitted slots stay null and are never created
// lazily.
//
// All mesh families share a single owned `VkPipelineLayout`
// (`m_sharedPipelineLayout`), so `viewSet` (`set = 0`), `materialSet` (`set = 1`),
// and the canonical mesh push constants remain bound across bucket switches and
// fused opaque -> translucent transitions without redundant Vulkan rebinds.
// ---------------------------------------------------------------------------
vk::Pipeline::CreateInfo MeshPass::opaquePipelineCreateInfo(
    const MeshPassConfig& cfg, VkFormat colorFormat, VkFormat depthFormat, bool coreMaterial, bool alphaMask,
    bool implicit, bool writeNormalGBuffer, bool compact, bool doubleSided,
    const VkSpecializationInfo& specialization) const {
    auto info = makeMeshPipelineCreateInfo(
        colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
        doubleSided ? MeshPipelineVariant::OpaqueDoubleSided : MeshPipelineVariant::OpaqueSingleSided,
        writeNormalGBuffer, compact, cfg.ambientProbe, specialization, coreMaterial,
        cfg.fullDirectLighting, m_sharedPipelineLayout, cfg.sampleCount, cfg.directOutput,
        cfg.fragmentDensityMap, alphaMask, implicit,
        writeNormalGBuffer && cfg.attachments.velocityBuffer, false, false, false,
        cfg.temporalDepthHistoryMode);
    if ((alphaMask && cfg.opaqueAlphaMaskRecipeSelection) ||
        (!alphaMask && !implicit && cfg.opaqueSolidRecipeSelection))
        info.retainShaderContentIdentity = true;
    info.viewMask = cfg.viewMask;
    return info;
}

bool MeshPass::admitsOpaquePipelineVariant(
    const MeshPassConfig& cfg, std::size_t key, bool alphaMask, bool implicit) noexcept {
    MeshOpaqueFamilySelection selection;
    selection.writeNormalGBufferConstraint = cfg.writeNormalGBufferConstraint;
    selection.directOutput = cfg.directOutput;
    selection.compactInstancePipelines = cfg.compactInstancePipelines;
    if (alphaMask && cfg.opaqueAlphaMaskRecipeSelection)
        selection.lanes = cfg.opaqueAlphaMaskRecipeSelection->lanes;
    if (!alphaMask && !implicit && cfg.opaqueSolidRecipeSelection)
        selection.lanes = cfg.opaqueSolidRecipeSelection->lanes;
    return admitsMeshOpaqueVariant(selection, key);
}

MeshPass::OpaquePipelineFamily MeshPass::buildOpaquePipelineFamily(
    const MeshPassConfig& cfg, VkFormat colorFormat, VkFormat depthFormat, bool coreMaterial,
    bool alphaMask, bool implicit, LiteralRegistry* registry,
    MeshShaderArtifacts& artifacts, OrdinaryOpaqueShaderArtifacts* ordinaryArtifacts) const {
    OpaquePipelineFamily family{};
    const auto make = [this, registry, &artifacts, ordinaryArtifacts](vk::Pipeline::CreateInfo info) {
        return createArtifactPipeline(std::move(info), registry, artifacts, ordinaryArtifacts);
    };
    // The table index itself is the feature bitfield. Walking 0..7 makes the
    // construction proof simple: every admitted opaque ABI combination for the
    // active attachment plan and instance-layout selection is built exactly once.
    static_assert(OpaquePipelineFamily::kVariantCount == kMeshOpaqueVariantCount);
    for (std::size_t key = 0; key < kMeshOpaqueVariantCount; ++key) {
        if (!admitsOpaquePipelineVariant(cfg, key, alphaMask, implicit)) continue;
        const auto variant = meshOpaqueVariant(key);
        const bool writeNormalGBuffer = variant.writeNormalGBuffer;
        const bool compact = variant.compact;
        const bool doubleSided = variant.doubleSided;
        // Reuse the existing full extended opaque slots. Ordinary/core,
        // compact, masked and implicit pipelines keep terrain specialized off.
        const FragmentOutputSpecialization values(cfg.directTonemapCurve, false,
            cfg.terrainLayersEnabled && !coreMaterial && !compact && !alphaMask && !implicit,
            cfg.directOutput && cfg.shadowCascadeCount == 1u);
        const auto specialization = values.meshInfo();
        auto info = opaquePipelineCreateInfo(cfg, colorFormat, depthFormat,
            coreMaterial, alphaMask, implicit, writeNormalGBuffer, compact, doubleSided, specialization);
        family.variants[key] = make(std::move(info));
    }
    return family;
}

MeshPass::PipelineGeneration MeshPass::buildPipelineGeneration(
        const MeshPassConfig& cfg, VkFormat colorFormat, VkFormat depthFormat) const {
    validateOpaqueSolidSelection(cfg);
    validateOpaqueAlphaMaskSelection(cfg);
    if (!validTemporalDepthHistoryMode(cfg.temporalDepthHistoryMode) ||
        (temporalDepthHistoryEnabled(cfg.temporalDepthHistoryMode) &&
         (!temporalDepthHistoryBuilt() || cfg.sampleCount != VK_SAMPLE_COUNT_1_BIT || cfg.directOutput || cfg.fragmentDensityMap ||
          cfg.planarReflectionOnly || cfg.reflectionVertexClipEnabled || cfg.translucentEnabled ||
          cfg.waterVerticesEnabled || cfg.compactInstancePipelines || cfg.opaqueAlphaMaskPipelines ||
          cfg.digitalPanelSetLayout != VK_NULL_HANDLE || MGFX_ENABLE_IMPLICIT_GBUFFER ||
          !cfg.attachments.normalGBuffer || !cfg.attachments.velocityBuffer ||
          !cfg.writeNormalGBufferConstraint.value_or(false) ||
          (m_ctx && m_ctx->device().properties().limits.maxColorAttachments <
              (separateTemporalExpectedDepth(cfg.temporalDepthHistoryMode) ? 4u : 3u)))))
        throw std::invalid_argument("MeshPass temporal depth observation requires the ordinary rigid opaque recipe");
    if (colorFormat == VK_FORMAT_UNDEFINED || depthFormat == VK_FORMAT_UNDEFINED ||
        !isValidMsaaSampleCount(static_cast<std::uint32_t>(cfg.sampleCount)) ||
        (cfg.directOutput && !directPresentationColorFormat(colorFormat)) ||
        (!cfg.directOutput && (cfg.directTonemapCurve.has_value() ||
                                cfg.fragmentDensityMap || cfg.inlineUnlitMaterials || cfg.texturedUnlitMaterials)) ||
        (cfg.analyticUnlitGuides && (!cfg.directOutput || !cfg.inlineUnlitMaterials)) ||
        (cfg.singleSampleTranslucency &&
         (cfg.directOutput || cfg.planarReflectionOnly || cfg.sampleCount != VK_SAMPLE_COUNT_4_BIT ||
          cfg.fragmentDensityMap || cfg.attachments.normalGBuffer || cfg.attachments.velocityBuffer ||
          cfg.writeNormalGBufferConstraint.value_or(false))) ||
        (cfg.viewMask != 0 &&
         (!cfg.directOutput || cfg.planarReflectionOnly ||
          cfg.singleSampleTranslucency || !m_ctx || !m_ctx->device().supportsMultiview())) ||
        (cfg.waterVerticesEnabled && !cfg.translucentEnabled)) {
        throw std::invalid_argument("MeshPass requires compatible color/depth/sample formats");
    }

    PipelineGeneration generation{};
    const auto translucentSamples = cfg.singleSampleTranslucency ? VK_SAMPLE_COUNT_1_BIT : cfg.sampleCount;
    if (cfg.allowLiteralReload || cfg.allowColdSolidPreparation) {
        generation.literalRegistry = std::make_unique<LiteralRegistry>();
        generation.literalRegistry->reserve(kMaxLiteralReloadSlots);
    }
    const auto make = [this, &cfg, registry = generation.literalRegistry.get(), &generation](vk::Pipeline::CreateInfo info) {
        if (!cfg.planarReflectionOnly) info.viewMask = cfg.viewMask;
        return createArtifactPipeline(std::move(info), registry, generation.shaderArtifacts);
    };
    const auto finalizeArtifacts = [&generation] {
        auto& paths = generation.shaderArtifacts.paths;
        std::sort(paths.begin(), paths.end());
        paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    };
    generation.colorFormat = colorFormat;
    generation.depthFormat = depthFormat;
    if (cfg.planarReflectionOnly) {
        if (cfg.translucentEnabled || cfg.waterVerticesEnabled || cfg.directOutput ||
            cfg.attachments.normalGBuffer || cfg.attachments.velocityBuffer ||
            (cfg.writeNormalGBufferConstraint && *cfg.writeNormalGBufferConstraint) ||
            cfg.sampleCount != VK_SAMPLE_COUNT_1_BIT ||
            cfg.ambientProbe != MeshAmbientProbe::Stable) {
            throw std::invalid_argument("reflection mesh requires an HDR-only single-sample opaque family");
        }
        for (bool compact : {false, true}) {
            if (compact && !cfg.compactInstancePipelines) continue;
            const FragmentOutputSpecialization values(cfg.directTonemapCurve, false,
                cfg.terrainLayersEnabled && !compact);
            const auto specialization = values.meshInfo();
            // Late clipping is the bounded fallback for both solid and masked
            // draws when clip distance is unavailable. Facing is handled per draw.
            generation.reflectionFallback[compact ? 1u : 0u] = make(
                makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                    cfg.viewSetLayout, cfg.materialSetLayout,
                    MeshPipelineVariant::OpaqueDoubleSided, false, compact,
                    cfg.ambientProbe, specialization, false, cfg.fullDirectLighting,
                    m_sharedPipelineLayout, cfg.sampleCount, false, false,
                    false, false, false, false, false, true));
            if (!cfg.reflectionVertexClipEnabled || !m_ctx->device().supportsShaderClipDistance())
                continue;
            for (bool sided : {false, true}) {
                const std::size_t slot = (compact ? 2u : 0u) | (sided ? 1u : 0u);
                if (m_cfg.allowLiteralReload && m_literalRegistry && m_reflectionClipRecipeFailed[slot]) {
                    generation.reflectionClipFailed[slot] = true;
                    continue;
                }
                try {
                    generation.reflectionSolid[slot] = make(
                        makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                            cfg.viewSetLayout, cfg.materialSetLayout,
                            sided ? MeshPipelineVariant::OpaqueDoubleSided : MeshPipelineVariant::OpaqueSingleSided,
                            false, compact, cfg.ambientProbe, specialization, false, cfg.fullDirectLighting,
                            m_sharedPipelineLayout, cfg.sampleCount, false, false,
                            false, false, false, false, true, false));
                } catch (const vk::VulkanError& error) {
                    if (error.result() == VK_ERROR_DEVICE_LOST || error.result() == VK_ERROR_SURFACE_LOST_KHR)
                        throw;
                    if (m_cfg.allowLiteralReload && m_literalRegistry) throw;
                    generation.reflectionClipFailed[slot] = true;
                } catch (const std::bad_alloc&) {
                    throw;
                } catch (const std::exception&) {
                    if (m_cfg.allowLiteralReload && m_literalRegistry) throw;
                    generation.reflectionClipFailed[slot] = true;
                }
            }
        }
        finalizeArtifacts();
        return generation;
    }
    auto* registry = generation.literalRegistry.get();
    // Non-authoring selected families still compare all loaded identities
    // within this generation, including paths shared across solid and mask.
    LiteralRegistry selectedIdentityRegistry;
    auto* solidRegistry = registry;
    if (!solidRegistry && cfg.opaqueSolidRecipeSelection)
        solidRegistry = &selectedIdentityRegistry;
    const auto families = meshOpaqueShaderFamilies(
        MGFX_ENABLE_IMPLICIT_GBUFFER && !cfg.directOutput && !cfg.planarReflectionOnly);
    for (const auto& family : families) {
        if (family.implicit) continue;
        auto& destination = family.coreMaterial ? generation.coreOpaque : generation.extendedOpaque;
        destination = buildOpaquePipelineFamily(cfg, colorFormat, depthFormat,
            family.coreMaterial, false, false, solidRegistry, generation.shaderArtifacts,
            &generation.ordinaryOpaqueArtifacts);
    }
    if (cfg.opaqueAlphaMaskPipelines) {
        auto* maskRegistry = registry;
        if (!maskRegistry && cfg.opaqueAlphaMaskRecipeSelection)
            maskRegistry = &selectedIdentityRegistry;
        for (const auto& family : families) {
            if (family.implicit) continue;
            auto& destination = family.coreMaterial ? generation.coreMasked : generation.extendedMasked;
            destination = buildOpaquePipelineFamily(cfg, colorFormat, depthFormat,
                family.coreMaterial, true, false, maskRegistry, generation.shaderArtifacts,
                &generation.ordinaryOpaqueArtifacts);
        }
    }
    auto& paths = generation.ordinaryOpaqueArtifacts.paths;
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    for (const auto& family : families) {
        if (!family.implicit) continue;
        generation.implicitOpaque = buildOpaquePipelineFamily(cfg, colorFormat, depthFormat,
            family.coreMaterial, false, family.implicit, registry, generation.shaderArtifacts);
    }
    if(cfg.digitalPanelSetLayout) {
        const FragmentOutputSpecialization values(cfg.directTonemapCurve);
        const auto specialization=values.meshInfo();
        for(bool normals:{false,true}) {
            if((cfg.directOutput&&normals)||(cfg.writeNormalGBufferConstraint&&normals!=*cfg.writeNormalGBufferConstraint))continue;
            for(bool sided:{false,true}) {
                auto info=makeMeshPipelineCreateInfo(colorFormat,depthFormat,cfg.viewSetLayout,cfg.materialSetLayout,
                    sided?MeshPipelineVariant::OpaqueDoubleSided:MeshPipelineVariant::OpaqueSingleSided,
                    normals,false,MeshAmbientProbe::Stable,specialization,true,false,m_sharedPipelineLayout,
                    cfg.sampleCount,cfg.directOutput,cfg.fragmentDensityMap,false,false,
                    normals && cfg.attachments.velocityBuffer);
                std::vector<std::pair<std::string,std::string>> defines;
                if(!normals)defines.emplace_back("MGFX_MESH_WRITE_NORMAL_GBUFFER","0");
                if(normals && !cfg.attachments.velocityBuffer)defines.emplace_back("MGFX_MESH_WRITE_VELOCITY","0");
                if(cfg.directOutput)defines.emplace_back("MGFX_MESH_DIRECT_OUTPUT","1");
                info.fragmentShaderPath=vk::shaderVariantPath("shaders/mesh_digital_panel.frag",defines);
                info.setLayouts.push_back(cfg.digitalPanelSetLayout);
                generation.digitalOpaque.variants[OpaquePipelineFamily::variantIndex(normals,false,sided)]=
                    make(info);
            }
        }
    }
    if (cfg.directOutput) {
        buildDirectSpecializedPipelines(
            generation, cfg, colorFormat, depthFormat, translucentSamples);
    }

    if (cfg.translucentEnabled) {
        const FragmentOutputSpecialization values(cfg.directTonemapCurve, true, false,
            cfg.directOutput && cfg.shadowCascadeCount == 1u);
        const auto specialization = values.meshInfo();
        // Direct output has no G-buffer attachments at all: HDR-only variants only.
        const bool buildNormalGBufferVariants = !cfg.directOutput &&
            (!cfg.writeNormalGBufferConstraint.has_value() ||
             *cfg.writeNormalGBufferConstraint);
        const bool buildHdrOnlyVariants = cfg.directOutput ||
            !cfg.writeNormalGBufferConstraint.has_value() ||
            !*cfg.writeNormalGBufferConstraint;
        const bool translucentCoreMaterial = !cfg.fullDirectLighting;

        if (buildNormalGBufferVariants) {
            generation.translucentPipeline = make(
                makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                                           cfg.viewSetLayout, cfg.materialSetLayout,
                                           MeshPipelineVariant::TranslucentSingleSided,
                                           true, false, cfg.ambientProbe, specialization,
                                           translucentCoreMaterial, cfg.fullDirectLighting,
                                           m_sharedPipelineLayout, translucentSamples, cfg.directOutput,
                                           cfg.fragmentDensityMap, false, false,
                                           cfg.attachments.velocityBuffer));
            generation.translucentPipelineDoubleSided = make(
                makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                                           cfg.viewSetLayout, cfg.materialSetLayout,
                                           MeshPipelineVariant::TranslucentDoubleSided,
                                           true, false, cfg.ambientProbe, specialization,
                                           translucentCoreMaterial, cfg.fullDirectLighting,
                                           m_sharedPipelineLayout, translucentSamples, cfg.directOutput,
                                           cfg.fragmentDensityMap, false, false,
                                           cfg.attachments.velocityBuffer));
        }
        if (buildHdrOnlyVariants) {
            generation.translucentPipelineHdrOnly = make(
                makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                                           cfg.viewSetLayout, cfg.materialSetLayout,
                                           MeshPipelineVariant::TranslucentSingleSided,
                                           false, false, cfg.ambientProbe, specialization,
                                           translucentCoreMaterial, cfg.fullDirectLighting,
                                           m_sharedPipelineLayout, translucentSamples, cfg.directOutput,
                                           cfg.fragmentDensityMap));
            generation.translucentPipelineHdrOnlyDoubleSided = make(
                makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                                           cfg.viewSetLayout, cfg.materialSetLayout,
                                           MeshPipelineVariant::TranslucentDoubleSided,
                                           false, false, cfg.ambientProbe, specialization,
                                           translucentCoreMaterial, cfg.fullDirectLighting,
                                           m_sharedPipelineLayout, translucentSamples, cfg.directOutput,
                                           cfg.fragmentDensityMap));
        }
        for (bool normals : {false, true}) {
            if ((normals && !buildNormalGBufferVariants) ||
                (!normals && !buildHdrOnlyVariants)) continue;
            for (bool sided : {false, true}) {
                const auto variant = sided ? MeshPipelineVariant::TranslucentDoubleSided
                                           : MeshPipelineVariant::TranslucentSingleSided;
                const auto index = (normals ? 2u : 0u) | (sided ? 1u : 0u);
                generation.translucentMasked[index] = make(
                    makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                        cfg.viewSetLayout, cfg.materialSetLayout, variant,
                        normals, false, cfg.ambientProbe, specialization,
                        translucentCoreMaterial, cfg.fullDirectLighting,
                        m_sharedPipelineLayout, translucentSamples, cfg.directOutput,
                        cfg.fragmentDensityMap, true, false,
                        normals && cfg.attachments.velocityBuffer));
                if (cfg.waterVerticesEnabled) {
                    for (bool masked : {false, true}) {
                        const auto waterIndex = (normals ? 4u : 0u) |
                                                (masked ? 2u : 0u) | (sided ? 1u : 0u);
                        generation.waterVertex[waterIndex] = make(
                            makeMeshPipelineCreateInfo(colorFormat, depthFormat,
                                cfg.viewSetLayout, cfg.materialSetLayout, variant,
                                normals, false, cfg.ambientProbe, specialization,
                                translucentCoreMaterial, cfg.fullDirectLighting,
                                m_sharedPipelineLayout, translucentSamples, cfg.directOutput,
                                cfg.fragmentDensityMap, masked, false,
                                normals && cfg.attachments.velocityBuffer, true));
                    }
                }
            }
        }
    }

    finalizeArtifacts();
    return generation;
}

void MeshPass::buildDirectSpecializedPipelines(
        PipelineGeneration& generation, const MeshPassConfig& cfg,
        VkFormat colorFormat, VkFormat depthFormat,
        VkSampleCountFlagBits translucentSamples) const {
    const auto make = [this, &cfg, registry = generation.literalRegistry.get(),
                       &generation](vk::Pipeline::CreateInfo info) {
        if (!cfg.planarReflectionOnly) info.viewMask = cfg.viewMask;
        return createArtifactPipeline(std::move(info), registry, generation.shaderArtifacts);
    };

    const FragmentOutputSpecialization values(cfg.directTonemapCurve);
    const auto specialization = values.directInfo();
    for (std::size_t sidedness = 0; sidedness < generation.opaqueUnlit.size(); ++sidedness) {
        generation.opaqueUnlit[sidedness] = make(
            makeOpaqueUnlitPipelineCreateInfo(
                colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                specialization, cfg.fragmentDensityMap, cfg.inlineUnlitMaterials));
    }
    if (cfg.compactInstancePipelines && !cfg.writeNormalGBufferConstraint.value_or(false)) {
        for (std::size_t sidedness = 0; sidedness < generation.opaqueUnlitCompact.size(); ++sidedness) {
            generation.opaqueUnlitCompact[sidedness] = make(
                makeOpaqueUnlitPipelineCreateInfo(
                    colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                    m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                    specialization, cfg.fragmentDensityMap, false,
                    false, false, false, true));
        }
    }
    if (cfg.texturedUnlitMaterials) {
        for (std::size_t sidedness = 0; sidedness < generation.texturedUnlit.size(); ++sidedness) {
            generation.texturedUnlit[sidedness] = make(
                makeOpaqueUnlitPipelineCreateInfo(
                    colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                    m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                    specialization, cfg.fragmentDensityMap, false, true));
        }
        if (cfg.compactInstancePipelines && !cfg.writeNormalGBufferConstraint.value_or(false)) {
            for (std::size_t sidedness = 0; sidedness < generation.texturedUnlitCompact.size(); ++sidedness) {
                generation.texturedUnlitCompact[sidedness] = make(
                    makeOpaqueUnlitPipelineCreateInfo(
                        colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                        m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                        specialization, cfg.fragmentDensityMap, false,
                        true, false, false, true));
            }
        }
    }
    if (cfg.analyticUnlitGuides) {
        for (std::size_t sidedness = 0; sidedness < generation.opaqueUnlitGuide.size(); ++sidedness) {
            auto info = makeOpaqueUnlitPipelineCreateInfo(
                colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                specialization, cfg.fragmentDensityMap, true);
            info.vertexShaderPath = "shaders/mesh_opaque_unlit_guide.vert.spv";
            info.fragmentShaderPath = "shaders/mesh_opaque_unlit_guide.frag.spv";
            generation.opaqueUnlitGuide[sidedness] = make(std::move(info));
        }
    }
    if (cfg.translucentEnabled) {
        for (std::size_t sidedness = 0; sidedness < generation.translucentUnlit.size(); ++sidedness) {
            generation.translucentUnlit[sidedness] = make(
                makeTranslucentUnlitPipelineCreateInfo(
                    colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                    m_sharedPipelineLayout, translucentSamples, sidedness != 0,
                    specialization, cfg.fragmentDensityMap, cfg.inlineUnlitMaterials));
        }
    }
    if (!cfg.rigid32VerticesEnabled || cfg.writeNormalGBufferConstraint.value_or(false)) {
        return;
    }

    for (std::size_t sidedness = 0; sidedness < 2u; ++sidedness) {
        generation.opaqueUnlitRigid32[sidedness] = make(
            makeOpaqueUnlitPipelineCreateInfo(
                colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                specialization, cfg.fragmentDensityMap, cfg.inlineUnlitMaterials,
                false, true, false, false));
        if (cfg.texturedUnlitMaterials) {
            generation.texturedUnlitRigid32[sidedness] = make(
                makeOpaqueUnlitPipelineCreateInfo(
                    colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                    m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                    specialization, cfg.fragmentDensityMap, false,
                    true, true, false, false));
        }
        for (bool rigid32 : {false, true}) {
            const std::size_t affineSlot = (rigid32 ? 2u : 0u) | sidedness;
            generation.opaqueUnlitAffine64[affineSlot] = make(
                makeOpaqueUnlitPipelineCreateInfo(
                    colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                    m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                    specialization, cfg.fragmentDensityMap, cfg.inlineUnlitMaterials,
                    false, rigid32, true, false));
            if (cfg.texturedUnlitMaterials) {
                generation.texturedUnlitAffine64[affineSlot] = make(
                    makeOpaqueUnlitPipelineCreateInfo(
                        colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                        m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                        specialization, cfg.fragmentDensityMap, false,
                        true, rigid32, true, false, false));
                generation.texturedUnlitArrayAffine64[affineSlot] = make(
                    makeOpaqueUnlitPipelineCreateInfo(
                        colorFormat, depthFormat, cfg.viewSetLayout, cfg.materialSetLayout,
                        m_sharedPipelineLayout, cfg.sampleCount, sidedness != 0,
                        specialization, cfg.fragmentDensityMap, false,
                        true, rigid32, true, false, true));
            }
        }
    }

    const FragmentOutputSpecialization rigid32Values(cfg.directTonemapCurve, false, false,
        cfg.directOutput && cfg.shadowCascadeCount == 1u);
    const auto rigid32Spec = rigid32Values.meshInfo();
    DirectMeshPipelineOptions baseOpts{
        .colorFormat = colorFormat,
        .depthFormat = depthFormat,
        .cfg = &cfg,
        .sharedLayout = m_sharedPipelineLayout,
        .specialization = &rigid32Spec,
    };
    for (bool coreMaterial : {false, true}) {
        baseOpts.coreMaterial = coreMaterial;
        auto& solidDest = coreMaterial ? generation.coreOpaqueRigid32
                                       : generation.extendedOpaqueRigid32;
        for (std::size_t sidedness = 0; sidedness < 2u; ++sidedness) {
            baseOpts.variant = sidedness != 0u
                ? MeshPipelineVariant::OpaqueDoubleSided
                : MeshPipelineVariant::OpaqueSingleSided;

            auto rigid32Opts = baseOpts;
            rigid32Opts.rigid32Vertex = true;
            solidDest[sidedness] = make(
                makeDirectRigidOrAffinePipelineCreateInfo(rigid32Opts));
            if (cfg.opaqueAlphaMaskPipelines) {
                auto& maskDest = coreMaterial ? generation.coreMaskedRigid32
                                              : generation.extendedMaskedRigid32;
                auto maskedRigid32Opts = rigid32Opts;
                maskedRigid32Opts.alphaMask = true;
                maskDest[sidedness] = make(
                    makeDirectRigidOrAffinePipelineCreateInfo(maskedRigid32Opts));
            }
            for (bool rigid32 : {false, true}) {
                const std::size_t affineSlot = (rigid32 ? 2u : 0u) | sidedness;
                auto affineOpts = baseOpts;
                affineOpts.rigid32Vertex = rigid32;
                affineOpts.affine64Instance = true;

                auto& affineSolidDest = coreMaterial
                    ? generation.coreOpaqueAffine64
                    : generation.extendedOpaqueAffine64;
                affineSolidDest[affineSlot] = make(
                    makeDirectRigidOrAffinePipelineCreateInfo(affineOpts));
                if (cfg.opaqueAlphaMaskPipelines) {
                    auto& affineMaskDest = coreMaterial
                        ? generation.coreMaskedAffine64
                        : generation.extendedMaskedAffine64;
                    auto maskedAffineOpts = affineOpts;
                    maskedAffineOpts.alphaMask = true;
                    affineMaskDest[affineSlot] = make(
                        makeDirectRigidOrAffinePipelineCreateInfo(maskedAffineOpts));
                }
                if (coreMaterial) {
                    auto arrayAffineOpts = affineOpts;
                    arrayAffineOpts.arrayMaterial = true;
                    generation.coreOpaqueArrayAffine64[affineSlot] = make(
                        makeDirectRigidOrAffinePipelineCreateInfo(arrayAffineOpts));
                }
            }
        }
    }
}

void MeshPass::publishPipelineGeneration(PipelineGeneration&& generation) noexcept {
    m_literalRegistry = std::move(generation.literalRegistry);
    m_ordinaryOpaqueArtifacts = std::move(generation.ordinaryOpaqueArtifacts);
    m_shaderArtifacts = std::move(generation.shaderArtifacts);
    m_cfg.hdrFormat = generation.colorFormat;
    m_cfg.depthFormat = generation.depthFormat;
    m_extendedOpaque = std::move(generation.extendedOpaque);
    m_coreOpaque = std::move(generation.coreOpaque);
    m_extendedMasked = std::move(generation.extendedMasked);
    m_coreMasked = std::move(generation.coreMasked);
    m_implicitOpaque = std::move(generation.implicitOpaque);
    m_digitalOpaque = std::move(generation.digitalOpaque);
    m_opaqueUnlit = std::move(generation.opaqueUnlit);
    m_opaqueUnlitRigid32 = std::move(generation.opaqueUnlitRigid32);
    m_opaqueUnlitAffine64 = std::move(generation.opaqueUnlitAffine64);
    m_opaqueUnlitCompact = std::move(generation.opaqueUnlitCompact);
    m_opaqueUnlitGuide = std::move(generation.opaqueUnlitGuide);
    m_texturedUnlit = std::move(generation.texturedUnlit);
    m_texturedUnlitRigid32 = std::move(generation.texturedUnlitRigid32);
    m_texturedUnlitAffine64 = std::move(generation.texturedUnlitAffine64);
    m_texturedUnlitArrayAffine64 = std::move(generation.texturedUnlitArrayAffine64);
    m_texturedUnlitCompact = std::move(generation.texturedUnlitCompact);
    m_translucentUnlit = std::move(generation.translucentUnlit);
    m_coreOpaqueRigid32 = std::move(generation.coreOpaqueRigid32);
    m_extendedOpaqueRigid32 = std::move(generation.extendedOpaqueRigid32);
    m_coreMaskedRigid32 = std::move(generation.coreMaskedRigid32);
    m_extendedMaskedRigid32 = std::move(generation.extendedMaskedRigid32);
    m_coreOpaqueAffine64 = std::move(generation.coreOpaqueAffine64);
    m_extendedOpaqueAffine64 = std::move(generation.extendedOpaqueAffine64);
    m_coreMaskedAffine64 = std::move(generation.coreMaskedAffine64);
    m_extendedMaskedAffine64 = std::move(generation.extendedMaskedAffine64);
    m_coreOpaqueArrayAffine64 = std::move(generation.coreOpaqueArrayAffine64);
    m_translucentPipeline = std::move(generation.translucentPipeline);
    m_translucentPipelineDoubleSided = std::move(generation.translucentPipelineDoubleSided);
    m_translucentPipelineHdrOnly = std::move(generation.translucentPipelineHdrOnly);
    m_translucentPipelineHdrOnlyDoubleSided =
        std::move(generation.translucentPipelineHdrOnlyDoubleSided);
    m_translucentMasked = std::move(generation.translucentMasked);
    m_waterVertexPipelines = std::move(generation.waterVertex);
    m_reflectionSolidPipelines = std::move(generation.reflectionSolid);
    m_reflectionFallbackPipelines = std::move(generation.reflectionFallback);
    m_reflectionClipRecipeFailed = generation.reflectionClipFailed;
}

bool MeshPass::preparePipelineFormats(VkFormat colorFormat, VkFormat depthFormat) {
    discardPreparedPipelineFormats();
    if (colorFormat == m_cfg.hdrFormat && depthFormat == m_cfg.depthFormat) return false;
    if (m_literalRegistryRevision == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("mesh literal recipe revision exhausted");
    m_preparedPipelineGeneration =
        std::make_unique<PipelineGeneration>(buildPipelineGeneration(m_cfg, colorFormat, depthFormat));
    return true;
}

void MeshPass::commitPreparedPipelineFormats() noexcept {
    if (!m_preparedPipelineGeneration) return;

    auto& pending = *m_preparedPipelineGeneration;
    ++m_literalRegistryRevision;
    m_cfg.hdrFormat = pending.colorFormat;
    m_cfg.depthFormat = pending.depthFormat;
    std::swap(m_ordinaryOpaqueArtifacts, pending.ordinaryOpaqueArtifacts);
    std::swap(m_shaderArtifacts, pending.shaderArtifacts);
    std::swap(m_extendedOpaque, pending.extendedOpaque);
    std::swap(m_coreOpaque, pending.coreOpaque);
    std::swap(m_extendedMasked, pending.extendedMasked);
    std::swap(m_coreMasked, pending.coreMasked);
    std::swap(m_implicitOpaque, pending.implicitOpaque);
    std::swap(m_digitalOpaque, pending.digitalOpaque);
    std::swap(m_opaqueUnlit, pending.opaqueUnlit);
    std::swap(m_opaqueUnlitRigid32, pending.opaqueUnlitRigid32);
    std::swap(m_opaqueUnlitAffine64, pending.opaqueUnlitAffine64);
    std::swap(m_opaqueUnlitCompact, pending.opaqueUnlitCompact);
    std::swap(m_opaqueUnlitGuide, pending.opaqueUnlitGuide);
    std::swap(m_texturedUnlit, pending.texturedUnlit);
    std::swap(m_texturedUnlitRigid32, pending.texturedUnlitRigid32);
    std::swap(m_texturedUnlitAffine64, pending.texturedUnlitAffine64);
    std::swap(m_texturedUnlitArrayAffine64, pending.texturedUnlitArrayAffine64);
    std::swap(m_texturedUnlitCompact, pending.texturedUnlitCompact);
    std::swap(m_translucentUnlit, pending.translucentUnlit);
    std::swap(m_coreOpaqueRigid32, pending.coreOpaqueRigid32);
    std::swap(m_extendedOpaqueRigid32, pending.extendedOpaqueRigid32);
    std::swap(m_coreMaskedRigid32, pending.coreMaskedRigid32);
    std::swap(m_extendedMaskedRigid32, pending.extendedMaskedRigid32);
    std::swap(m_coreOpaqueAffine64, pending.coreOpaqueAffine64);
    std::swap(m_extendedOpaqueAffine64, pending.extendedOpaqueAffine64);
    std::swap(m_coreMaskedAffine64, pending.coreMaskedAffine64);
    std::swap(m_extendedMaskedAffine64, pending.extendedMaskedAffine64);
    std::swap(m_coreOpaqueArrayAffine64, pending.coreOpaqueArrayAffine64);
    m_translucentPipeline.swap(pending.translucentPipeline);
    m_translucentPipelineDoubleSided.swap(pending.translucentPipelineDoubleSided);
    m_translucentPipelineHdrOnly.swap(pending.translucentPipelineHdrOnly);
    m_translucentPipelineHdrOnlyDoubleSided.swap(
        pending.translucentPipelineHdrOnlyDoubleSided);
    std::swap(m_translucentMasked, pending.translucentMasked);
    std::swap(m_waterVertexPipelines, pending.waterVertex);
    std::swap(m_reflectionSolidPipelines, pending.reflectionSolid);
    std::swap(m_reflectionFallbackPipelines, pending.reflectionFallback);
    std::swap(m_reflectionClipRecipeFailed, pending.reflectionClipFailed);
    m_literalRegistry.swap(pending.literalRegistry);
    m_preparedPipelineGeneration.reset();
}

void MeshPass::discardPreparedPipelineFormats() noexcept {
    m_preparedPipelineGeneration.reset();
}

const vk::Pipeline* MeshPass::meshPipelineFor(MeshSurfacePass pass,
                                             bool doubleSided,
                                             const FrameRenderPlan& plan,
                                             bool isCompact,
                                             MaterialExecutionClass executionClass,
                                             bool waterVertex,
                                             bool rigid32Vertex,
                                             bool affine64Instance,
                                             bool domainArrayMaterial) const {
    if (domainArrayMaterial) {
        if (!affine64Instance || !m_cfg.directOutput || plan.writeNormalGBuffer ||
            isCompact || waterVertex || pass != MeshSurfacePass::Opaque) {
            return nullptr;
        }
        const std::size_t slot = (rigid32Vertex ? 2u : 0u) | (doubleSided ? 1u : 0u);
        if (executionClass == MaterialExecutionClass::OpaqueUnlitTextured) {
            return m_texturedUnlitArrayAffine64[slot].get();
        }
        if (executionClass == MaterialExecutionClass::CorePbr) {
            return m_coreOpaqueArrayAffine64[slot].get();
        }
        return nullptr;
    }
    if (affine64Instance) {
        if (!m_cfg.directOutput || plan.writeNormalGBuffer || isCompact || waterVertex) {
            return nullptr;
        }
        const std::size_t slot = (rigid32Vertex ? 2u : 0u) | (doubleSided ? 1u : 0u);
        if (pass == MeshSurfacePass::Opaque) {
            if (executionClass == MaterialExecutionClass::OpaqueUnlit) {
                if (const auto* unlit = m_opaqueUnlitAffine64[slot].get()) return unlit;
                return m_coreOpaqueAffine64[slot].get();
            }
            if (executionClass == MaterialExecutionClass::OpaqueUnlitTextured) {
                if (const auto* unlit = m_texturedUnlitAffine64[slot].get()) return unlit;
                return m_coreOpaqueAffine64[slot].get();
            }
        }
        if (executionClass != MaterialExecutionClass::CorePbr &&
            executionClass != MaterialExecutionClass::ExtendedPbr) {
            return nullptr;
        }
        if (pass == MeshSurfacePass::OpaqueAlphaMask) {
            return (executionClass == MaterialExecutionClass::ExtendedPbr
                        ? m_extendedMaskedAffine64[slot]
                        : m_coreMaskedAffine64[slot]).get();
        }
        if (pass == MeshSurfacePass::Opaque) {
            return (executionClass == MaterialExecutionClass::ExtendedPbr
                        ? m_extendedOpaqueAffine64[slot]
                        : m_coreOpaqueAffine64[slot]).get();
        }
        return nullptr;
    }
    if (rigid32Vertex) {
        if (!m_cfg.directOutput || plan.writeNormalGBuffer || isCompact || waterVertex) {
            return nullptr;
        }
        const std::size_t slot = doubleSided ? 1u : 0u;
        if (pass == MeshSurfacePass::Opaque) {
            if (executionClass == MaterialExecutionClass::OpaqueUnlit) {
                if (const auto* unlit = m_opaqueUnlitRigid32[slot].get()) return unlit;
                return m_coreOpaqueRigid32[slot].get();
            }
            if (executionClass == MaterialExecutionClass::OpaqueUnlitTextured) {
                if (const auto* unlit = m_texturedUnlitRigid32[slot].get()) return unlit;
                return m_coreOpaqueRigid32[slot].get();
            }
        }
        if (executionClass != MaterialExecutionClass::CorePbr &&
            executionClass != MaterialExecutionClass::ExtendedPbr) {
            return nullptr;
        }
        if (pass == MeshSurfacePass::OpaqueAlphaMask) {
            return (executionClass == MaterialExecutionClass::ExtendedPbr
                        ? m_extendedMaskedRigid32[slot]
                        : m_coreMaskedRigid32[slot]).get();
        }
        if (pass == MeshSurfacePass::Opaque) {
            return (executionClass == MaterialExecutionClass::ExtendedPbr
                        ? m_extendedOpaqueRigid32[slot]
                        : m_coreOpaqueRigid32[slot]).get();
        }
        return nullptr;
    }
    if (waterVertex) {
        if (isCompact || (pass != MeshSurfacePass::Translucent &&
                          pass != MeshSurfacePass::TranslucentAlphaMask) ||
            executionClass == MaterialExecutionClass::DigitalPanel) return nullptr;
        const bool masked = pass == MeshSurfacePass::TranslucentAlphaMask;
        const std::size_t slot = (plan.writeNormalGBuffer ? 4u : 0u) |
                                 (masked ? 2u : 0u) | (doubleSided ? 1u : 0u);
        return m_waterVertexPipelines[slot].get();
    }
    if (pass == MeshSurfacePass::OpaqueImplicitGBuffer) {
        if (waterVertex || m_cfg.directOutput || executionClass == MaterialExecutionClass::DigitalPanel ||
            executionClass == MaterialExecutionClass::OpaqueUnlitGuide) return nullptr;
        return m_implicitOpaque.get(plan.writeNormalGBuffer, isCompact, doubleSided);
    }
    if (pass == MeshSurfacePass::OpaqueAlphaMask) {
        if (waterVertex || executionClass == MaterialExecutionClass::DigitalPanel ||
            executionClass == MaterialExecutionClass::OpaqueUnlitGuide) return nullptr;
        const auto& family = executionClass == MaterialExecutionClass::ExtendedPbr
            ? m_extendedMasked : m_coreMasked;
        return family.get(plan.writeNormalGBuffer, isCompact, doubleSided);
    }
    if (pass == MeshSurfacePass::TranslucentAlphaMask) {
        if (waterVertex || isCompact || executionClass == MaterialExecutionClass::DigitalPanel) return nullptr;
        return m_translucentMasked[(plan.writeNormalGBuffer ? 2u : 0u) |
                                   (doubleSided ? 1u : 0u)].get();
    }
    if(executionClass==MaterialExecutionClass::DigitalPanel) {
        if(pass!=MeshSurfacePass::Opaque||isCompact||!m_cfg.digitalPanelSetLayout)return nullptr;
        return m_digitalOpaque.get(plan.writeNormalGBuffer,false,doubleSided);
    }
    if (executionClass == MaterialExecutionClass::OpaqueUnlitGuide) {
        if (pass != MeshSurfacePass::Opaque || !m_cfg.directOutput ||
            plan.writeNormalGBuffer || isCompact) return nullptr;
        return m_opaqueUnlitGuide[doubleSided ? 1u : 0u].get();
    }
    if (pass == MeshSurfacePass::Translucent) {
        // CompactInstanceData currently has no translucent shader/pipeline
        // family. Fail closed instead of accidentally binding the full
        // InstanceData vertex layout if a malformed/future submission reaches
        // this path. Adding compact translucency must be an explicit ABI
        // extension, not an implicit pipeline fallback.
        if (isCompact) return nullptr;

        if (executionClass == MaterialExecutionClass::TranslucentUnlit &&
            m_cfg.directOutput && !plan.writeNormalGBuffer) {
            if (const auto* unlit = m_translucentUnlit[doubleSided ? 1u : 0u].get()) {
                return unlit;
            }
        }

        if (plan.writeNormalGBuffer) {
            if (doubleSided && m_translucentPipelineDoubleSided) {
                return m_translucentPipelineDoubleSided.get();
            }
            return m_translucentPipeline.get();
        }
        if (doubleSided && m_translucentPipelineHdrOnlyDoubleSided) {
            return m_translucentPipelineHdrOnlyDoubleSided.get();
        }
        return m_translucentPipelineHdrOnly.get();
    }

    switch (executionClass) {
    case MaterialExecutionClass::DigitalPanel:
        return nullptr; // handled above, never reinterpret as ordinary unlit
    case MaterialExecutionClass::OpaqueUnlitGuide:
        return nullptr; // handled above; never use a general color shader
    case MaterialExecutionClass::OpaqueUnlitTextured:
        if (m_cfg.directOutput && !plan.writeNormalGBuffer && texturedUnlitPipelinesAvailable()) {
            const auto* unlit = (isCompact ? m_texturedUnlitCompact[doubleSided ? 1u : 0u]
                                           : m_texturedUnlit[doubleSided ? 1u : 0u]).get();
            if (unlit) return unlit;
        }
        return m_coreOpaque.get(plan.writeNormalGBuffer, isCompact, doubleSided);
    case MaterialExecutionClass::OpaqueUnlit:
        if (m_cfg.directOutput && !plan.writeNormalGBuffer) {
            const auto* unlit = (isCompact ? m_opaqueUnlitCompact[doubleSided ? 1u : 0u]
                                           : m_opaqueUnlit[doubleSided ? 1u : 0u]).get();
            if (unlit) return unlit;
        }
        // Standalone callers can request this material candidate with a broader
        // attachment/layout contract. Core retains the matching unlit semantics.
        return m_coreOpaque.get(plan.writeNormalGBuffer, isCompact, doubleSided);
    case MaterialExecutionClass::CorePbr:
    case MaterialExecutionClass::TranslucentUnlit:
        return m_coreOpaque.get(plan.writeNormalGBuffer, isCompact, doubleSided);
    case MaterialExecutionClass::ExtendedPbr:
        return m_extendedOpaque.get(plan.writeNormalGBuffer, isCompact, doubleSided);
    }
    return nullptr;
}

MeshPass::MaterialBinding MeshPass::materialBindingForPipeline(
        const vk::Pipeline* pipeline) const noexcept {
    if (m_cfg.inlineUnlitMaterials && pipeline &&
        (pipeline == m_opaqueUnlit[0].get() || pipeline == m_opaqueUnlit[1].get() ||
         pipeline == m_opaqueUnlitRigid32[0].get() || pipeline == m_opaqueUnlitRigid32[1].get() ||
         pipeline == m_opaqueUnlitAffine64[0].get() || pipeline == m_opaqueUnlitAffine64[1].get() ||
         pipeline == m_opaqueUnlitAffine64[2].get() || pipeline == m_opaqueUnlitAffine64[3].get() ||
         pipeline == m_opaqueUnlitGuide[0].get() || pipeline == m_opaqueUnlitGuide[1].get() ||
         pipeline == m_translucentUnlit[0].get() || pipeline == m_translucentUnlit[1].get())) {
        return MaterialBinding::InlineUnlit;
    }
    return MaterialBinding::Descriptor;
}

template <typename VisibilityPredicate>
std::size_t MeshPass::tryRecordDirectCoalescedSpan(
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
        bool* guideCommandRecorded) {
    if (cursor >= indices.size()) return 0;
    const auto& first = items[indices[cursor]];
    if (first.isIndirect) return 0;

    const bool bindMat = (materialBinding == MaterialBinding::Descriptor);

    if (multiDrawAvailable && m_directIndirectFrameActive &&
        m_directIndirectFrameSlot < m_directIndirectRings.size() &&
        maxPacketDraws > 1u &&
        first.indexCount > 0u && first.instanceCount > 0u &&
        !first.nonIndexedIndirect) {
        auto& ring = m_directIndirectRings[m_directIndirectFrameSlot];
        if (ring.buffer && m_directIndirectCommandCursor + 2u <= ring.capacityCommands) {
            const std::uint32_t maxAvail = std::min<std::uint32_t>(
                maxPacketDraws, ring.capacityCommands - m_directIndirectCommandCursor);
            m_directIndirectScratch.clear();
            m_directIndirectScratch.push_back(VkDrawIndexedIndirectCommand{
                .indexCount = first.indexCount,
                .instanceCount = first.instanceCount,
                .firstIndex = effectiveFirstIndex(first),
                .vertexOffset = effectiveVertexOffset(first),
                .firstInstance = first.firstInstance,
            });
            const Drawable::Item* lastVisibleItem = &first;
            std::size_t spanCount = 1;
            while (cursor + spanCount < indices.size()) {
                const auto& candidate = items[indices[cursor + spanCount]];
                if (!canShareDirectMultiDrawState(first, candidate, bindMat)) break;
                if (!isCandidateVisible(candidate)) {
                    lastVisibleItem = nullptr;
                    ++spanCount;
                    continue;
                }
                if (candidate.indexCount == 0u || candidate.instanceCount == 0u) {
                    lastVisibleItem = nullptr;
                    ++spanCount;
                    continue;
                }
                auto& tailCmd = m_directIndirectScratch.back();
                if (lastVisibleItem != nullptr &&
                    canShareDirectInstanceRun(*lastVisibleItem, candidate, bindMat,
                                              tailCmd.instanceCount)) {
                    tailCmd.instanceCount += candidate.instanceCount;
                    lastVisibleItem = &candidate;
                    ++spanCount;
                    continue;
                }
                if (lastVisibleItem != nullptr &&
                    canShareDirectIndexRun(*lastVisibleItem, candidate, bindMat) &&
                    candidate.indexCount <=
                        std::numeric_limits<std::uint32_t>::max() - tailCmd.indexCount) {
                    tailCmd.indexCount += candidate.indexCount;
                    lastVisibleItem = &candidate;
                    ++spanCount;
                    continue;
                }
                if (m_directIndirectScratch.size() >= maxAvail) break;
                m_directIndirectScratch.push_back(VkDrawIndexedIndirectCommand{
                    .indexCount = candidate.indexCount,
                    .instanceCount = candidate.instanceCount,
                    .firstIndex = effectiveFirstIndex(candidate),
                    .vertexOffset = effectiveVertexOffset(candidate),
                    .firstInstance = candidate.firstInstance,
                });
                lastVisibleItem = &candidate;
                ++spanCount;
            }
            if (spanCount > 1u) {
                if (bindItemDrawState(cmd, first, pipelineLayout,
                                      materialBinding, shadowCascadeIdx, shadowMatrixSpace,
                                      extraFeatureFlags, materialLibrary,
                                      bindingState, temporalMotion)) {
                    if (m_directIndirectScratch.size() == 1u) {
                        const auto& cmd0 = m_directIndirectScratch.front();
                        recordDrawIndexed(cmd, cmd0.indexCount, cmd0.instanceCount,
                                         cmd0.firstIndex, cmd0.vertexOffset,
                                         cmd0.firstInstance);
                    } else {
                        const auto cmdCount =
                            static_cast<std::uint32_t>(m_directIndirectScratch.size());
                        const VkDeviceSize byteOffset =
                            static_cast<VkDeviceSize>(m_directIndirectCommandCursor) *
                            sizeof(VkDrawIndexedIndirectCommand);
                        auto* dst = static_cast<VkDrawIndexedIndirectCommand*>(
                            ring.buffer->mapped()) + m_directIndirectCommandCursor;
                        std::memcpy(dst, m_directIndirectScratch.data(),
                                    static_cast<std::size_t>(cmdCount) *
                                        sizeof(VkDrawIndexedIndirectCommand));
                        m_directIndirectCommandCursor += cmdCount;
                        recordDrawIndexedIndirect(cmd, ring.buffer->handle(),
                                                 byteOffset, cmdCount,
                                                 sizeof(VkDrawIndexedIndirectCommand));
                    }
                    if (guideCommandRecorded) *guideCommandRecorded = true;
                }
                return spanCount;
            }
        }
    }

    std::size_t runCount = 1;
    std::uint32_t mergedInstanceCount = first.instanceCount;
    while (cursor + runCount < indices.size()) {
        const auto& previous = items[indices[cursor + runCount - 1]];
        const auto& candidate = items[indices[cursor + runCount]];
        if (!canShareDirectInstanceRun(
                previous, candidate, bindMat, mergedInstanceCount)) break;
        if (!isCandidateVisible(candidate)) {
            break;
        }
        mergedInstanceCount += candidate.instanceCount;
        ++runCount;
    }
    if (runCount > 1) {
        if (bindItemDrawState(cmd, first, pipelineLayout,
                              materialBinding, shadowCascadeIdx, shadowMatrixSpace,
                              extraFeatureFlags, materialLibrary,
                              bindingState, temporalMotion)) {
            recordDrawIndexed(cmd, first.indexCount, mergedInstanceCount,
                             effectiveFirstIndex(first), effectiveVertexOffset(first),
                             first.firstInstance);
            if (guideCommandRecorded) *guideCommandRecorded = true;
        }
        return runCount;
    }

    std::size_t indexRunCount = 1;
    std::uint32_t mergedIndexCount = first.indexCount;
    while (cursor + indexRunCount < indices.size()) {
        const auto& previous = items[indices[cursor + indexRunCount - 1]];
        const auto& candidate = items[indices[cursor + indexRunCount]];
        if (!canShareDirectIndexRun(previous, candidate, bindMat) ||
            candidate.indexCount >
                std::numeric_limits<std::uint32_t>::max() - mergedIndexCount) {
            break;
        }
        if (!isCandidateVisible(candidate)) {
            break;
        }
        mergedIndexCount += candidate.indexCount;
        ++indexRunCount;
    }
    if (indexRunCount > 1) {
        if (bindItemDrawState(cmd, first, pipelineLayout,
                              materialBinding, shadowCascadeIdx, shadowMatrixSpace,
                              extraFeatureFlags, materialLibrary,
                              bindingState, temporalMotion)) {
            recordDrawIndexed(cmd, mergedIndexCount, first.instanceCount,
                             effectiveFirstIndex(first), effectiveVertexOffset(first),
                             first.firstInstance);
            if (guideCommandRecorded) *guideCommandRecorded = true;
        }
        return indexRunCount;
    }

    return 0;
}

void MeshPass::recordIndexedDraws(
        VkCommandBuffer cmd,
        std::span<const Drawable::Item> items,
        std::span<const FrameDrawIndex::ItemIndex> itemIndices,
        VkPipelineLayout pipelineLayout,
        bool bindMaterial,
        std::uint32_t shadowCascadeIdx,
        std::uint32_t shadowMatrixSpace,
        std::uint32_t extraFeatureFlags,
        MaterialLibrary* materialLibrary,
        VkBuffer indirectBuffer,
        VkDeviceSize indirectOffset,
        const math::vec4* frustumClipPlanes,
        const vk::Pipeline* deferredPipeline,
        VkDescriptorSet deferredViewSet,
        DrawBindingState* sharedBindingState,
        bool singleCascadeShadow) {
    DrawBindingState localBindingState{};
    DrawBindingState& bindingState =
        sharedBindingState ? *sharedBindingState : localBindingState;
    bool bucketPipelineBound = (deferredPipeline == nullptr);
    const MaterialBinding materialBinding = bindMaterial
        ? MaterialBinding::Descriptor : MaterialBinding::None;
    const bool multiDrawAvailable =
        m_ctx && m_ctx->device().supportsMultiDrawIndirect();
    const std::uint32_t maxPacketDraws = multiDrawAvailable
        ? std::min(m_ctx->device().properties().limits.maxDrawIndirectCount,
                   indirectDrawCountLimit()) : 1u;
    std::size_t cursor = 0;
    while (cursor < itemIndices.size()) {
        const auto& it = items[itemIndices[cursor]];
        if (shouldSkipOuterCascadeSmallCaster(
                it, shadowCascadeIdx, shadowMatrixSpace, singleCascadeShadow) ||
            !pbr::isShadowCasterWithinFrustum(
                it.worldBounds,
                it.cullingEligible,
                it.isIndirect, it.hasSkinning, frustumClipPlanes)) {
            ++cursor;
            continue;
        }
        if (!bucketPipelineBound) {
            deferredPipeline->bind(cmd);
            if (deferredViewSet != VK_NULL_HANDLE &&
                bindingState.viewSet != deferredViewSet) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        pipelineLayout, 0, 1, &deferredViewSet,
                                        0, nullptr);
                bindingState.viewSet = deferredViewSet;
            }
            bucketPipelineBound = true;
        }

        if (indirectBuffer == VK_NULL_HANDLE && !it.isIndirect) {
            const auto isCandidateVisible = [&](const Drawable::Item& candidate) noexcept {
                return !shouldSkipOuterCascadeSmallCaster(
                           candidate, shadowCascadeIdx, shadowMatrixSpace, singleCascadeShadow) &&
                       pbr::isShadowCasterWithinFrustum(
                           candidate.worldBounds,
                           candidate.cullingEligible,
                           candidate.isIndirect, candidate.hasSkinning, frustumClipPlanes);
            };
            const std::size_t coalesced = tryRecordDirectCoalescedSpan(
                cmd, items, itemIndices, cursor, pipelineLayout, materialBinding,
                shadowCascadeIdx, shadowMatrixSpace, extraFeatureFlags, materialLibrary,
                bindingState, false, multiDrawAvailable, maxPacketDraws,
                isCandidateVisible);
            if (coalesced > 0) {
                cursor += coalesced;
                continue;
            }
        }

        recordItemDrawWithState(cmd, it, pipelineLayout, materialBinding,
                                shadowCascadeIdx, shadowMatrixSpace,
                                extraFeatureFlags, materialLibrary, bindingState,
                                false, indirectBuffer, indirectOffset);
        ++cursor;
    }
}

bool MeshPass::bindItemDrawState(VkCommandBuffer cmd, const Drawable::Item& it,
                                     VkPipelineLayout pipelineLayout,
                                     MaterialBinding materialBinding,
                                     std::uint32_t shadowCascadeIdx,
                                     std::uint32_t shadowMatrixSpace,
                                     std::uint32_t extraFeatureFlags,
                                     MaterialLibrary* materialLibrary,
                                     DrawBindingState& bindingState,
                                     bool temporalMotion) {
    const auto shape = meshBufferShape(it.mesh != nullptr, it.dynamicVbo != VK_NULL_HANDLE,
                                       it.isIndirect, it.nonIndexedIndirect);
    const auto rejected = [&](const char* why) {
        if (m_captureDiagnosticOpaque) {
            ++m_captureDiagnosticSkipped;
            logMeshCapture("pass=%u bind=rejected reason=%s material=%u first=%u instances=%u indices=%u\n",
                           m_captureDiagnosticPass, why, it.material, it.firstInstance,
                           it.instanceCount, it.indexCount);
        }
        return false;
    };
    if (shape == MeshBufferShape::Invalid) return rejected("invalid-mesh-shape");
    const VkBuffer vbo = it.dynamicVbo != VK_NULL_HANDLE ? it.dynamicVbo : it.mesh->vertexBuffer();
    const VkBuffer ibo = shape == MeshBufferShape::Indexed ? it.mesh->indexBuffer() : VK_NULL_HANDLE;
    if (vbo == VK_NULL_HANDLE || (shape == MeshBufferShape::Indexed && ibo == VK_NULL_HANDLE))
        return rejected("missing-vertex-or-index-buffer");
    if (materialBinding != MaterialBinding::None) {
        if (!materialLibrary || it.material >= materialLibrary->count()) {
            return rejected("material-out-of-range");
        }
        // FrameDrawIndex checks cached frozen facts once. Standalone MeshPass
        // callers receive the same explicit refusal, rather than silently
        // interpreting layer weights as ordinary material overrides.
        if (it.hasTerrainLayerBindings ||
            (it.featureFlags & pbr::kFeatureFlagLayeredTerrain) != 0u) {
            const auto& material = materialLibrary->getForDraw(it.material);
            if (!m_cfg.terrainLayersEnabled || !DrawQueue::terrainDrawSupported(it) ||
                !material.terrainLayersComplete || !material.hasTerrainLayerBindings)
                throw std::invalid_argument("terrain draw is incompatible with mesh pipeline or frozen material");
        }
    }
    if (materialBinding == MaterialBinding::Descriptor) {
        // All MeshPass pipelines share m_sharedPipelineLayout and all masked
        // ShadowPass pipelines share m_maskedPipelineLayout, so materialLayout
        // matches across every bucket switch after the initial bind.
        if (bindingState.materialLayout != pipelineLayout) {
            bindingState.materialLayout = pipelineLayout;
            bindingState.material = kInvalidMaterial;
        }
        if (bindingState.material != it.material) {
            VkDescriptorSet matSet = materialLibrary->get(it.material).set;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipelineLayout, 1, 1, &matSet, 0, nullptr);
            bindingState.material = it.material;
        }
    }
    if(it.executionClass==MaterialExecutionClass::DigitalPanel) {
        if(!it.digitalPanelSet||!DrawQueue::digitalPanelDrawSupported(it))return rejected("digital-panel-invalid");
        if(bindingState.digitalPanelSet!=it.digitalPanelSet) {
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelineLayout,2,1,&it.digitalPanelSet,0,nullptr);
            bindingState.digitalPanelSet=it.digitalPanelSet;
        }
    }

    pbr::MeshPushConstantBlock pc{};
    pc.modelMatrix         = it.groupModel;
    pc.baseColor           = it.baseColorTint;
    pc.renderMode          = static_cast<std::uint32_t>(it.renderMode);
    const bool rigidPredecessorAvailable = temporalMotion && !m_cfg.directOutput &&
        m_cfg.attachments.velocityBuffer && !it.isCompact &&
        it.temporalRigidPredecessorValid;
    // Graph-owned scene reads are admitted by the pass, never by authored
    // push bits alone. Reflection requests apply only to translucent draws.
    const std::uint32_t authoredFlags = it.featureFlags &
        ~(pbr::kFeatureFlagTemporalRigidHistory | pbr::kFeatureFlagRefraction |
          pbr::kFeatureFlagPlanarReflection | pbr::kFeatureFlagGroupOrthoUniform |
          pbr::kFeatureFlagGroupIdentity);
    const std::uint32_t admittedFlags = extraFeatureFlags &
        ~(pbr::kFeatureFlagTemporalRigidHistory | pbr::kFeatureFlagRefraction |
          pbr::kFeatureFlagPlanarReflection | pbr::kFeatureFlagGroupOrthoUniform |
          pbr::kFeatureFlagGroupIdentity);
    const bool groupIdentity = sameMat4Exact(it.groupModel, math::mat4{1.0f});
    const bool groupOrthoUniform =
        it.affine64Instance &&
        (groupIdentity || vk::isPositiveUniformOrthogonalMat3(it.groupModel));
    pc.featureFlags        = authoredFlags | admittedFlags
                            | admittedSceneReadFlags(it.translucent, extraFeatureFlags)
                            | (it.hasSkinning ? pbr::kFeatureFlagSkinning : 0u)
                            | (groupOrthoUniform ? pbr::kFeatureFlagGroupOrthoUniform : 0u)
                            | (groupIdentity ? pbr::kFeatureFlagGroupIdentity : 0u)
                            | (rigidPredecessorAvailable
                                ? pbr::kFeatureFlagTemporalRigidHistory : 0u);
    // This word is shared by shadowCascadeIdx and temporalTransformIndex.
    // Shadow and reflection callers pass temporalMotion=false, preserving the
    // shadow matrix index rather than replacing it with a motion index.
    pc.shadowCascadeIdx    = rigidPredecessorAvailable
        ? it.temporalTransformIndex : shadowCascadeIdx;
    pc.shadowMatrixSpace   = shadowMatrixSpace;
    pc.extraData           = it.extraData;
    if (materialBinding == MaterialBinding::InlineUnlit) {
        if (m_captureDiagnosticOpaque && m_captureDiagnosticProbeDraw) {
            auto diagnosticMaterial = materialLibrary->get(it.material).publishedScalars;
            diagnosticMaterial.baseColorFactor = math::vec4(1.0f, 0.0f, 1.0f, 1.0f);
            diagnosticMaterial.emissive = math::vec4(0.0f);
            pbr::packInlineUnlitMaterial(pc, diagnosticMaterial);
        } else {
            pbr::packInlineUnlitMaterial(pc, materialLibrary->get(it.material).publishedScalars);
        }
    }
    // All MeshPass and ShadowPass pipeline layouts declare the identical 112B
    // VERTEX | FRAGMENT push-constant range at offset 0, so push constants
    // remain valid across pipeline switches under Vulkan layout compatibility.
    if (!bindingState.pushConstantsBound ||
        !sameMeshPushConstantsExact(bindingState.pushConstants, pc)) {
        vkCmdPushConstants(cmd, pipelineLayout,
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                            0, sizeof(pc), &pc);
        bindingState.pushConstantLayout = pipelineLayout;
        bindingState.pushConstants      = pc;
        bindingState.pushConstantsBound = true;
    }

    if (!bindingState.instanceBound ||
        bindingState.instanceBuffer != it.instanceBuf ||
        bindingState.instanceOffset != it.instanceOffset) {
        VkDeviceSize off = it.instanceOffset;
        vkCmdBindVertexBuffers(cmd, vk::kInstanceBinding, 1, &it.instanceBuf, &off);
        bindingState.instanceBuffer = it.instanceBuf;
        bindingState.instanceOffset = it.instanceOffset;
        bindingState.instanceBound = true;
    }

    VkDeviceSize vboOff = it.dynamicVbo != VK_NULL_HANDLE ? it.dynamicVboOffset : 0;
    if (!bindingState.vertexBound ||
        bindingState.vertexBuffer != vbo ||
        bindingState.vertexOffset != vboOff) {
        vkCmdBindVertexBuffers(cmd, 0, 1, &vbo, &vboOff);
        bindingState.vertexBuffer = vbo;
        bindingState.vertexOffset = vboOff;
        bindingState.vertexBound = true;
    }

    if (shape == MeshBufferShape::Indexed &&
        (!bindingState.indexBound || bindingState.indexBuffer != ibo)) {
        vkCmdBindIndexBuffer(cmd, ibo, 0, VK_INDEX_TYPE_UINT32);
        bindingState.indexBuffer = ibo;
        bindingState.indexBound = true;
    }
    if (m_captureDiagnosticOpaque) {
        ++m_captureDiagnosticBound;
        if (m_captureDiagnosticDetail++ < 40) {
            const bool descriptor = materialBinding != MaterialBinding::Descriptor ||
                (materialLibrary && it.material < materialLibrary->count() &&
                 materialLibrary->get(it.material).set != VK_NULL_HANDLE);
            logMeshCapture("pass=%u bind=accepted material=%u binding=%u descriptor=%d "
                "vbo=%d ibo=%d instanceBuffer=%d instanceOffset=%llu first=%u instances=%u "
                "firstIndex=%u indices=%u compact=%d skinning=%d indirect=%d mode=%u\n",
                m_captureDiagnosticPass, it.material, static_cast<unsigned>(materialBinding), int(descriptor),
                int(vbo != VK_NULL_HANDLE), int(ibo != VK_NULL_HANDLE), int(it.instanceBuf != VK_NULL_HANDLE),
                static_cast<unsigned long long>(it.instanceOffset), it.firstInstance, it.instanceCount,
                it.firstIndex, it.indexCount, int(it.isCompact), int(it.hasSkinning),
                int(it.isIndirect), static_cast<unsigned>(it.renderMode));
        }
    }
    return true;
}

bool MeshPass::recordItemDrawWithState(VkCommandBuffer cmd, const Drawable::Item& it,
                                       VkPipelineLayout pipelineLayout,
                                       MaterialBinding materialBinding,
                                       std::uint32_t shadowCascadeIdx,
                                       std::uint32_t shadowMatrixSpace,
                                       std::uint32_t extraFeatureFlags,
                                       MaterialLibrary* materialLibrary,
                                       DrawBindingState& bindingState,
                                       bool temporalMotion,
                                       VkBuffer indirectBuffer,
                                       VkDeviceSize indirectOffset) {
    if (!bindItemDrawState(cmd, it, pipelineLayout, materialBinding,
                           shadowCascadeIdx, shadowMatrixSpace, extraFeatureFlags,
                           materialLibrary, bindingState, temporalMotion)) {
        return false;
    }

    // External batches own GPU-authored counts and instance transforms. The
    // generic item culler only sees their CPU placeholders (zero counts and
    // one primitive's local bounds), so it cannot replace this command source.
    if (it.isIndirect) {
        recordIndirectCommands(cmd, it.indirectBuf, it.indirectOffset,
                               it.indirectDrawCount, it.indirectStride, !it.nonIndexedIndirect);
    } else if (indirectBuffer != VK_NULL_HANDLE &&
               it.cullingIndex != Drawable::Item::kNoCullingIndex) {
        recordDrawIndexedIndirect(cmd, indirectBuffer,
                                 indirectOffset + it.cullingIndex * sizeof(VkDrawIndexedIndirectCommand),
                                 1, sizeof(VkDrawIndexedIndirectCommand));
    } else {
        recordDrawIndexed(cmd, it.indexCount, it.instanceCount,
                         effectiveFirstIndex(it), effectiveVertexOffset(it), it.firstInstance);
    }
    return true;
}

void MeshPass::playbackOpaqueMainPass(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                                     std::span<const Drawable::Item> items,
                                     const FrameDrawIndex& drawIndex,
                                     const FrameRenderPlan& plan,
                                     const VkExtent2D& extent, const VkOffset2D& offset,
                                     MaterialLibrary* materialLibrary,
                                     VkBuffer indirectBuffer,
                                     VkDeviceSize indirectOffset,
                                     OpaqueDrawPhase phase,
                                     const math::vec4* frustumClipPlanes,
                                     DrawBindingState* sharedBindingState,
                                     bool setViewport,
                                     bool* guideCommandRecorded,
                                     const math::vec4* secondaryFrustumClipPlanes) {
    const std::uint32_t shadowFeatureFlags =
        plan.shadowsEnabled ? 0u : pbr::kFeatureFlagNoShadows;
    DrawBindingState localBindingState{};
    DrawBindingState& bindingState =
        sharedBindingState ? *sharedBindingState : localBindingState;
    // Only apply CPU frustum culling on direct-draw tiers (or non-indirect
    // passes) where GPU indirect culling is not active.
    const math::vec4* activeCpuClipPlanes =
        (indirectBuffer == VK_NULL_HANDLE) ? frustumClipPlanes : nullptr;
    const math::vec4* activeSecondaryCpuClipPlanes =
        (indirectBuffer == VK_NULL_HANDLE) ? secondaryFrustumClipPlanes : nullptr;

    // Every opaque pipeline variant renders into the same rectangle. Dynamic
    // viewport/scissor state is therefore pass-owned and programmed once,
    // while pipeline changes below affect only shader/raster state.
    if (setViewport) {
        vk::Pipeline::setViewportAndScissor(cmd, extent, offset);
    }

    const bool multiDrawAvailable =
        m_ctx && m_ctx->device().supportsMultiDrawIndirect();
    const std::uint32_t maxPacketDraws = multiDrawAvailable
        ? std::min(m_ctx->device().properties().limits.maxDrawIndirectCount,
                   indirectDrawCountLimit()) : 1u;
    m_captureDiagnosticOpaque = m_captureDiagnostic && phase == OpaqueDrawPhase::Early &&
                                m_captureDiagnosticPass < 2;
    if (m_captureDiagnosticOpaque) {
        m_captureDiagnosticDetail = m_captureDiagnosticDirect = m_captureDiagnosticIndirect = 0;
        m_captureDiagnosticBound = m_captureDiagnosticSkipped = 0;
    }

    // FrameDrawIndex already performed the bounded material/layout/cull-phase
    // classification once. Playback therefore touches only items owned by the
    // selected pipeline bucket instead of rescanning the complete draw list.
    for (const FrameDrawIndex::OpaqueBucket bucket : FrameDrawIndex::opaqueBucketOrder()) {
        const auto key = FrameDrawIndex::opaqueBucketKey(bucket);
        const bool recordGuide = guideCommandRecorded &&
            key.executionClass == MaterialExecutionClass::OpaqueUnlitGuide;
        const auto bucketItems = drawIndex.opaqueIndices(phase, bucket);
        if (bucketItems.empty()) continue;

        const pbr::FrustumCullResult bucketCull = pbr::classifyBucketStereoFrustum(
            drawIndex.opaqueBucketBounds(phase, bucket),
            activeCpuClipPlanes, activeSecondaryCpuClipPlanes);
        if (m_captureDiagnosticOpaque)
            logMeshCapture("pass=%u bucket=%u items=%zu frustum=%u execution=%u compact=%d doubleSided=%d\n",
                m_captureDiagnosticPass, static_cast<unsigned>(bucket), bucketItems.size(),
                static_cast<unsigned>(bucketCull), static_cast<unsigned>(key.executionClass),
                int(key.compact), int(key.doubleSided));
        if (bucketCull == pbr::FrustumCullResult::Outside) continue;
        const math::vec4* itemCpuClipPlanes =
            (bucketCull == pbr::FrustumCullResult::Inside) ? nullptr : activeCpuClipPlanes;
        const math::vec4* itemSecondaryCpuClipPlanes =
            (bucketCull == pbr::FrustumCullResult::Inside) ? nullptr : activeSecondaryCpuClipPlanes;

        const vk::Pipeline* boundPipeline = nullptr;
        std::size_t cursor = 0;
        while (cursor < bucketItems.size()) {
            const auto& first = items[bucketItems[cursor]];
            m_captureDiagnosticProbeDraw = false;
            if (first.waterVertex)
                throw std::invalid_argument("water vertex ABI is supported only for translucent draws");

            if (!pbr::isSphereWithinStereoFrustum(
                    first.worldBounds,
                    first.cullingEligible,
                    first.isIndirect, first.hasSkinning,
                    itemCpuClipPlanes, itemSecondaryCpuClipPlanes)) {
                ++cursor;
                continue;
            }

            const bool implicit = first.renderMode == pbr::RenderMode::ImplicitGBufferInjection;
#if !MGFX_ENABLE_IMPLICIT_GBUFFER
            if (implicit)
                throw std::invalid_argument("implicit G-buffer mesh requires MGFX_ENABLE_IMPLICIT_GBUFFER=ON");
#endif
            if (implicit && first.alphaTestedShadow)
                throw std::invalid_argument("masked implicit mesh recipe is unsupported");
            const auto surface = implicit ? MeshSurfacePass::OpaqueImplicitGBuffer
                : first.alphaTestedShadow ? MeshSurfacePass::OpaqueAlphaMask
                                          : MeshSurfacePass::Opaque;
            const vk::Pipeline* pipeline = meshPipelineFor(
                surface, key.doubleSided, plan, key.compact || first.isCompact, key.executionClass,
                false, first.rigid32Vertex, first.affine64Instance,
                first.domainArrayMaterial);
            if (!pipeline) throw std::invalid_argument("opaque mesh recipe is unavailable for this draw");
            if (m_captureDiagnosticOpaque && m_captureDiagnosticProbe && first.material < 4 &&
                key.executionClass == MaterialExecutionClass::CorePbr &&
                surface == MeshSurfacePass::Opaque && !key.compact &&
                !first.rigid32Vertex && !first.affine64Instance && !first.domainArrayMaterial) {
                const auto* probePipeline = meshPipelineFor(
                    surface, key.doubleSided, plan, false, MaterialExecutionClass::OpaqueUnlit);
                if (probePipeline && materialBindingForPipeline(probePipeline) == MaterialBinding::InlineUnlit) {
                    pipeline = probePipeline;
                    m_captureDiagnosticProbeDraw = true;
                    logMeshCapture("pass=%u DIAGNOSTIC floorMaterial=%u magenta-unlit-pipeline\n",
                                   m_captureDiagnosticPass, first.material);
                } else {
                    logMeshCapture("pass=%u DIAGNOSTIC floorMaterial=%u probe-pipeline-unavailable\n",
                                   m_captureDiagnosticPass, first.material);
                }
            }
            const MaterialBinding materialBinding = materialBindingForPipeline(pipeline);
            if (boundPipeline != pipeline) {
                if (m_captureDiagnosticOpaque)
                    logMeshCapture("pass=%u bucket=%u pipeline=available materialBinding=%u surface=%u\n",
                        m_captureDiagnosticPass, static_cast<unsigned>(bucket),
                        static_cast<unsigned>(materialBinding), static_cast<unsigned>(surface));
                pipeline->bind(cmd);
                if (viewSet != VK_NULL_HANDLE && bindingState.viewSet != viewSet) {
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                            pipeline->layout(),
                                            0, 1, &viewSet, 0, nullptr);
                    bindingState.viewSet = viewSet;
                }
                boundPipeline = pipeline;
            }

            // Only the generic culling stream can provide one tightly packed
            // VkDrawIndexedIndirectCommand array for multi-draw replay. Grow a
            // packet conservatively across adjacent bucket entries while every
            // command-state and push-constant dependency remains identical.
            // Per-leaf culling still happens independently because each command
            // keeps its own cullingIndex, bounds, instanceCount and firstInstance.
            std::size_t packetCount = 1;
            if (indirectBuffer != VK_NULL_HANDLE &&
                first.multiDrawPacketEligible &&
                first.cullingIndex != Drawable::Item::kNoCullingIndex &&
                !first.isIndirect) {
                while (cursor + packetCount < bucketItems.size() &&
                       packetCount < maxPacketDraws) {
                    const auto& previous =
                        items[bucketItems[cursor + packetCount - 1]];
                    const auto& candidate =
                        items[bucketItems[cursor + packetCount]];
                    if (!canShareOpaqueIndirectPacket(previous, candidate)) break;
                    ++packetCount;
                }
            }

            if (packetCount > 1 &&
                bindItemDrawState(cmd, first, pipeline->layout(),
                                  materialBinding, 0u, pbr::kShadowMatrixSpaceCascade,
                                  shadowFeatureFlags, materialLibrary, bindingState,
                                  plan.writeVelocityBuffer)) {
                recordDrawIndexedIndirect(
                    cmd, indirectBuffer,
                    indirectOffset +
                        first.cullingIndex * sizeof(VkDrawIndexedIndirectCommand),
                    static_cast<std::uint32_t>(packetCount),
                    sizeof(VkDrawIndexedIndirectCommand));
                if (recordGuide) *guideCommandRecorded = true;
                cursor += packetCount;
                continue;
            }

            // Direct-draw tier coalescing: when GPU indirect culling is inactive,
            // coalesce compatible visible suballocated/material-array batches into
            // host-visible VkDrawIndexedIndirectCommand multi-draw packets (while
            // fusing contiguous same-mesh instance/index runs in-place and never
            // bridging across frustum-culled gaps for range merges).
            if (indirectBuffer == VK_NULL_HANDLE && !first.isIndirect) {
                const auto isCandidateVisible = [&](const Drawable::Item& candidate) noexcept {
                    return pbr::isSphereWithinStereoFrustum(
                        candidate.worldBounds, candidate.cullingEligible,
                        candidate.isIndirect, candidate.hasSkinning,
                        itemCpuClipPlanes, itemSecondaryCpuClipPlanes);
                };
                const std::size_t coalesced = tryRecordDirectCoalescedSpan(
                    cmd, items, bucketItems, cursor, pipeline->layout(), materialBinding,
                    0u, pbr::kShadowMatrixSpaceCascade, shadowFeatureFlags, materialLibrary,
                    bindingState, plan.writeVelocityBuffer, multiDrawAvailable, maxPacketDraws,
                    isCandidateVisible, recordGuide ? guideCommandRecorded : nullptr);
                if (coalesced > 0) {
                    cursor += coalesced;
                    continue;
                }
            }

            const bool recorded = recordItemDrawWithState(cmd, first, pipeline->layout(),
                                    materialBinding, 0u, pbr::kShadowMatrixSpaceCascade,
                                    shadowFeatureFlags, materialLibrary,
                                    bindingState, plan.writeVelocityBuffer,
                                    indirectBuffer, indirectOffset);
            if (recordGuide && recorded) *guideCommandRecorded = true;
            ++cursor;
        }
    }
    if (m_captureDiagnosticOpaque) {
        logMeshCapture("pass=%u summary directIndexedCommands=%u indirectCommands=%u "
                       "successfulBinds=%u rejectedBinds=%u extent=%ux%u\n",
                       m_captureDiagnosticPass, m_captureDiagnosticDirect, m_captureDiagnosticIndirect,
                       m_captureDiagnosticBound, m_captureDiagnosticSkipped, extent.width, extent.height);
        ++m_captureDiagnosticPass;
        m_captureDiagnosticOpaque = false;
    }
}

void MeshPass::playbackTranslucentMainPass(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                                          std::span<const Drawable::Item> items,
                                          const FrameDrawIndex& drawIndex,
                                          const FrameRenderPlan& plan,
                                          const math::mat4& viewMatrix,
                                          const VkExtent2D& extent, const VkOffset2D& offset,
                                          MaterialLibrary* materialLibrary,
                                          VkBuffer indirectBuffer,
                                          VkDeviceSize indirectOffset,
                                          const math::vec4* frustumClipPlanes,
                                          DrawBindingState* sharedBindingState,
                                          bool setViewport,
                                          bool planarReflectionAdmitted,
                                          const math::vec4* secondaryFrustumClipPlanes) {
    if (!plan.translucentEnabled) return;

    const vk::Pipeline* boundPipeline = nullptr;
    DrawBindingState localBindingState{};
    DrawBindingState& bindingState =
        sharedBindingState ? *sharedBindingState : localBindingState;

    // Sort per view, not once globally: XR eyes have different view matrices.
    // FrameDrawIndex::rebuild() already cached item.worldBounds in world space.
    // Reject out-of-frustum translucent items before sorting so off-screen
    // crystals, water surfaces, and saber trail segments never enter the
    // O(N log N) sort heap or record GPU draw commands.
    const auto translucentItems = drawIndex.translucentIndices();
    if (translucentItems.empty()) return;
    requireDrawCapacity(DrawCapacityStage::TranslucentItems,
                        translucentItems.size(), m_cfg.maxDrawItemsPerFrame,
                        "MeshPass::playbackTranslucentMainPass");

    const pbr::FrustumCullResult translucentBucketResult =
        pbr::classifyBucketStereoFrustum(
            drawIndex.translucentBucketBounds(), frustumClipPlanes, secondaryFrustumClipPlanes);
    if (translucentBucketResult == pbr::FrustumCullResult::Outside) {
        return;
    }
    const math::vec4* itemFrustumPlanes =
        (translucentBucketResult == pbr::FrustumCullResult::Inside)
            ? nullptr
            : frustumClipPlanes;
    const math::vec4* itemSecondaryFrustumPlanes =
        (translucentBucketResult == pbr::FrustumCullResult::Inside)
            ? nullptr
            : secondaryFrustumClipPlanes;

    m_translucentOrderScratch.clear();
    const bool needsDepthSortKeys = translucentItems.size() > 1;
    for (std::size_t orderIndex = 0; orderIndex < translucentItems.size(); ++orderIndex) {
        const std::uint32_t itemIndex = translucentItems[orderIndex];
        const auto& item = items[itemIndex];
        if (!pbr::isSphereWithinStereoFrustum(
                item.worldBounds,
                item.cullingEligible,
                item.isIndirect, item.hasSkinning,
                itemFrustumPlanes, itemSecondaryFrustumPlanes)) {
            continue;
        }
        float depth = 0.0f;
        if (needsDepthSortKeys) {
            const float viewCenterZ =
                pbr::computeViewSpaceZ(viewMatrix, item.worldBounds.center);
            const float radius = item.worldBounds.radius;
            // Conventional camera space looks down -Z. Larger positive key means
            // farther from the eye and must draw first. Keep malformed values out
            // of the comparator so every key participates in a strict ordering.
            depth = -viewCenterZ + radius;
        }
        m_translucentOrderScratch.push_back({
            itemIndex,
            std::isfinite(depth) ? depth : -std::numeric_limits<float>::infinity()});
    }
    if (m_translucentOrderScratch.empty()) return;

    if (m_translucentOrderScratch.size() > 1) {
        const auto before = [](const TranslucentSortEntry& lhs,
                               const TranslucentSortEntry& rhs) noexcept {
            if (lhs.depth != rhs.depth) return lhs.depth > rhs.depth;
            return lhs.itemIndex < rhs.itemIndex;
        };
        // Heap ordering uses only this prepared range and scalar moves, with
        // O(N log N) worst-case work. The index tie preserves submission order
        // without stable_sort's separately owned temporary buffer.
        std::make_heap(m_translucentOrderScratch.begin(),
                       m_translucentOrderScratch.end(), before);
        std::sort_heap(m_translucentOrderScratch.begin(),
                       m_translucentOrderScratch.end(), before);
    }

    if (setViewport) {
        vk::Pipeline::setViewportAndScissor(cmd, extent, offset);
    }

    std::size_t cursor = 0;
    while (cursor < m_translucentOrderScratch.size()) {
        const auto& first = items[m_translucentOrderScratch[cursor].itemIndex];
        const bool wantsRefraction = requiresOpaqueSceneSample(
            first.usesRefraction, (first.featureFlags & pbr::kFeatureFlagRefraction) != 0u,
            (first.featureFlags & pbr::kFeatureFlagWaterSurfaceOnly) != 0u);
        const bool wantsPlanar = requiresPlanarReflection(first.usesSceneDepthWater,
            (first.featureFlags & pbr::kFeatureFlagPlanarReflection) != 0u,
            first.renderMode == pbr::RenderMode::Full, first.usesRefraction,
            (first.featureFlags & pbr::kFeatureFlagRefraction) != 0u,
            (first.featureFlags & pbr::kFeatureFlagWaterSurfaceOnly) != 0u);
        const std::uint32_t translucentExtraFlags =
            (plan.refractionEnabled && wantsRefraction ? pbr::kFeatureFlagRefraction : 0u) |
            (planarReflectionAdmitted && wantsPlanar &&
             ((first.featureFlags & pbr::kFeatureFlagWaterSurfaceOnly) != 0u ||
              (plan.refractionEnabled && wantsRefraction))
                ? pbr::kFeatureFlagPlanarReflection : 0u) |
            (plan.shadowsEnabled ? 0u : pbr::kFeatureFlagNoShadows);
        const MaterialExecutionClass firstExecClass =
            DrawQueue::translucentExecutionClass(first);
        if (first.renderMode == pbr::RenderMode::ImplicitGBufferInjection)
            throw std::invalid_argument("translucent implicit mesh recipe is unsupported");
        const vk::Pipeline* pipeline = meshPipelineFor(
            first.alphaTestedShadow ? MeshSurfacePass::TranslucentAlphaMask
                                    : MeshSurfacePass::Translucent,
            first.doubleSided, plan, first.isCompact,
            firstExecClass, first.waterVertex);
        if (!pipeline) {
            throw std::invalid_argument("translucent mesh recipe is unavailable for this draw");
        }
        const MaterialBinding materialBinding = materialBindingForPipeline(pipeline);
        if (boundPipeline != pipeline) {
            pipeline->bind(cmd);
            if (viewSet != VK_NULL_HANDLE && bindingState.viewSet != viewSet) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        pipeline->layout(),
                                        0, 1, &viewSet, 0, nullptr);
                bindingState.viewSet = viewSet;
            }
            boundPipeline = pipeline;
        }

        if (indirectBuffer == VK_NULL_HANDLE && !first.isIndirect) {
            std::size_t runCount = 1;
            std::uint32_t mergedInstanceCount = first.instanceCount;
            while (cursor + runCount < m_translucentOrderScratch.size()) {
                const auto& previous =
                    items[m_translucentOrderScratch[cursor + runCount - 1].itemIndex];
                const auto& candidate =
                    items[m_translucentOrderScratch[cursor + runCount].itemIndex];
                if (candidate.doubleSided != first.doubleSided ||
                    candidate.isCompact != first.isCompact ||
                    candidate.waterVertex != first.waterVertex ||
                    candidate.alphaTestedShadow != first.alphaTestedShadow ||
                    candidate.usesRefraction != first.usesRefraction ||
                    candidate.usesSceneDepthWater != first.usesSceneDepthWater ||
                    DrawQueue::translucentExecutionClass(candidate) != firstExecClass) {
                    break;
                }
                if (!canShareDirectInstanceRun(
                        previous, candidate, true, mergedInstanceCount)) break;
                mergedInstanceCount += candidate.instanceCount;
                ++runCount;
            }
            if (runCount > 1) {
                if (bindItemDrawState(cmd, first, pipeline->layout(),
                                      materialBinding, 0u, pbr::kShadowMatrixSpaceCascade,
                                      translucentExtraFlags, materialLibrary,
                                      bindingState, false)) {
                    recordDrawIndexed(cmd, first.indexCount, mergedInstanceCount,
                                     effectiveFirstIndex(first), effectiveVertexOffset(first),
                                     first.firstInstance);
                }
                cursor += runCount;
                continue;
            }
        }

        recordItemDrawWithState(cmd, first, pipeline->layout(),
                                materialBinding, 0u, pbr::kShadowMatrixSpaceCascade,
                                translucentExtraFlags, materialLibrary,
                                bindingState, false,
                                indirectBuffer, indirectOffset);
        ++cursor;
    }
}

void MeshPass::validate(std::vector<std::string>& failures) const {
    if (m_cfg.analyticUnlitGuides && !analyticUnlitGuidesAvailable()) {
        failures.push_back("analytic unlit guide pipelines missing");
    }
    if (m_cfg.translucentEnabled && !translucentPipelinesAvailable()) {
        failures.push_back("quality.translucentEnabled but translucent pipeline missing");
    }
}

} // namespace mgfx

namespace mgfx {
std::uint32_t MeshPass::indirectDrawCountLimit() const noexcept {
    const auto perCall = m_ctx ? indirectDrawBatchLimit(
        m_ctx->device().supportsMultiDrawIndirect(),
        m_ctx->device().properties().limits.maxDrawIndirectCount) : 0u;
    return m_cfg.indirectDrawRecording.maxDrawCount(perCall);
}

void MeshPass::recordDrawIndexed(VkCommandBuffer cmd, std::uint32_t indices,
                                std::uint32_t instances, std::uint32_t firstIndex,
                                std::int32_t vertexOffset, std::uint32_t firstInstance) {
    vkCmdDrawIndexed(cmd, indices, instances, firstIndex, vertexOffset, firstInstance);
    if (m_captureDiagnosticOpaque) ++m_captureDiagnosticDirect;
    if (m_drawCommandCounts.known) ++m_drawCommandCounts.directCalls;
}

void MeshPass::recordDrawIndexedIndirect(VkCommandBuffer cmd, VkBuffer buffer,
                                        VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    recordIndirectCommands(cmd, buffer, offset, count, stride, true);
}

void MeshPass::recordIndirectCommands(VkCommandBuffer cmd, VkBuffer buffer,
                                     VkDeviceSize offset, std::uint32_t count,
                                     std::uint32_t stride, bool indexed) {
    const auto perCall = m_ctx ? indirectDrawBatchLimit(
        m_ctx->device().supportsMultiDrawIndirect(),
        m_ctx->device().properties().limits.maxDrawIndirectCount) : 0u;
    recordMeshIndirectBatches(buffer, offset, count, stride, indexed, perCall,
        m_cfg.indirectDrawRecording.maxCallsPerBatch,
        [&](bool useIndices, const IndirectDrawBatches::Batch& batch) {
        if (useIndices)
            vkCmdDrawIndexedIndirect(cmd, buffer, batch.offset, batch.drawCount, batch.stride);
        else
            vkCmdDrawIndirect(cmd, buffer, batch.offset, batch.drawCount, batch.stride);
        if (m_captureDiagnosticOpaque) ++m_captureDiagnosticIndirect;
        if (m_drawCommandCounts.known) {
            ++m_drawCommandCounts.indirectCalls;
            m_drawCommandCounts.indirectPackets += batch.drawCount;
        }
    });
}

void MeshPass::prepare() {
    if (m_cfg.hdrFormat != VK_FORMAT_UNDEFINED && m_cfg.depthFormat != VK_FORMAT_UNDEFINED) {
        preparePipelineFormats(m_cfg.hdrFormat, m_cfg.depthFormat);
        commitPreparedPipelineFormats();
    }
}

void MeshPass::execute(const vk::FrameContext& /*fc*/) {
}

void MeshPass::cleanup() {
    discardPreparedPipelineFormats();
}

void MeshPass::initialize(const PipelineConfig& pcfg) {
    if (pcfg.viewSetLayout != m_cfg.viewSetLayout ||
        pcfg.materialSetLayout != m_cfg.materialSetLayout)
        throw std::invalid_argument("MeshPass cannot change its shared pipeline layout");

    if (pcfg.hdrFormat == m_cfg.hdrFormat && pcfg.depthFormat == m_cfg.depthFormat &&
        pcfg.translucentEnabled == m_cfg.translucentEnabled &&
        pcfg.sampleCount == m_cfg.sampleCount && pcfg.directOutput == m_cfg.directOutput &&
        pcfg.fragmentDensityMap == m_cfg.fragmentDensityMap &&
        pcfg.viewMask == m_cfg.viewMask &&
        pcfg.planarReflectionOnly == m_cfg.planarReflectionOnly &&
        pcfg.reflectionVertexClipEnabled == m_cfg.reflectionVertexClipEnabled &&
        pcfg.singleSampleTranslucency == m_cfg.singleSampleTranslucency)
        return;

    if (m_literalRegistryRevision == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("mesh literal recipe revision exhausted");

    auto candidate = m_cfg;
    candidate.hdrFormat = pcfg.hdrFormat;
    candidate.depthFormat = pcfg.depthFormat;
    candidate.translucentEnabled = pcfg.translucentEnabled;
    candidate.sampleCount = pcfg.sampleCount;
    candidate.directOutput = pcfg.directOutput;
    candidate.fragmentDensityMap = pcfg.fragmentDensityMap;
    candidate.viewMask = pcfg.viewMask;
    candidate.planarReflectionOnly = pcfg.planarReflectionOnly;
    candidate.reflectionVertexClipEnabled = pcfg.reflectionVertexClipEnabled;
    candidate.singleSampleTranslucency = pcfg.singleSampleTranslucency;
    auto generation = std::make_unique<PipelineGeneration>(
        buildPipelineGeneration(candidate, candidate.hdrFormat, candidate.depthFormat));

    // From here publication is no-throw. A failed build leaves the live and
    // any previously prepared generation, including their recipe state, intact.
    static_assert(std::is_nothrow_move_assignable_v<MeshPassConfig>);
    m_cfg = std::move(candidate);
    m_preparedPipelineGeneration = std::move(generation);
    commitPreparedPipelineFormats();
}

void MeshPass::render(VkCommandBuffer cmd, const RenderConfig& rcfg, DrawStats* stats) {
    DrawCommandCounts before = m_drawCommandCounts;
    FrameRenderPlan plan = rcfg.plan ? *rcfg.plan : FrameRenderPlan{};
    FrameDrawIndex emptyIndex;
    const FrameDrawIndex& drawIndex = rcfg.drawIndex ? *rcfg.drawIndex : emptyIndex;

    if (rcfg.mode == PipelineMode::Water || rcfg.mode == PipelineMode::Translucent) {
        math::mat4 identityView{1.0f};
        playbackTranslucentMainPass(cmd, rcfg.viewSet, rcfg.items, drawIndex, plan,
                                    identityView, rcfg.extent, rcfg.offset,
                                    rcfg.materialLibrary, rcfg.indirectBuffer,
                                    rcfg.indirectOffset, rcfg.frustumClipPlanes,
                                    rcfg.sharedBindingState, rcfg.setViewport);
    } else {
        playbackOpaqueMainPass(cmd, rcfg.viewSet, rcfg.items, drawIndex, plan,
                               rcfg.extent, rcfg.offset, rcfg.materialLibrary,
                               rcfg.indirectBuffer, rcfg.indirectOffset,
                               rcfg.phase, rcfg.frustumClipPlanes,
                               rcfg.sharedBindingState, rcfg.setViewport);
    }

    if (stats) {
        stats->drawCount = (m_drawCommandCounts.directCalls - before.directCalls) +
                           (m_drawCommandCounts.indirectCalls - before.indirectCalls);
        stats->instanceCount = static_cast<std::uint32_t>(rcfg.items.size());
        stats->indexCount = m_drawCommandCounts.indirectPackets - before.indirectPackets;
    }
}

void MeshPass::renderWater(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                           std::span<const Drawable::Item> items,
                           const FrameRenderPlan& plan,
                           const VkExtent2D& extent, const VkOffset2D& offset,
                           MaterialLibrary* materialLibrary, DrawStats* stats) {
    RenderConfig rcfg;
    rcfg.viewSet = viewSet;
    rcfg.items = items;
    rcfg.plan = &plan;
    rcfg.extent = extent;
    rcfg.offset = offset;
    rcfg.materialLibrary = materialLibrary;
    rcfg.mode = PipelineMode::Water;
    render(cmd, rcfg, stats);
}

bool MeshPass::hasWaterPipeline() const noexcept {
    return waterVertexPipelineAvailable(false, false) &&
           waterVertexPipelineAvailable(false, true);
}

bool MeshPass::waterVertexPipelineAvailable(bool alphaMask, bool doubleSided) const noexcept {
    if (!m_cfg.waterVerticesEnabled) return false;
    const auto exists = [&](bool normals) {
        const std::size_t slot = (normals ? 4u : 0u) |
                                 (alphaMask ? 2u : 0u) | (doubleSided ? 1u : 0u);
        return m_waterVertexPipelines[slot] != nullptr;
    };
    if (m_cfg.writeNormalGBufferConstraint)
        return exists(*m_cfg.writeNormalGBufferConstraint);
    return m_cfg.directOutput ? exists(false) : exists(false) && exists(true);
}

bool MeshPass::hasPipelineForMode(PipelineMode mode) const noexcept {
    return pipelineForMode(mode) != nullptr;
}

const vk::Pipeline* MeshPass::pipelineForMode(PipelineMode mode) const noexcept {
    const bool normals = m_cfg.writeNormalGBufferConstraint.value_or(false);
    switch (mode) {
        case PipelineMode::OpaqueSolid:
            return m_extendedOpaque.get(normals, false, false);
        case PipelineMode::OpaqueAlphaMask:
            return m_extendedMasked.get(normals, false, false);
        case PipelineMode::OpaqueImplicit:
            return m_implicitOpaque.get(normals, false, false);
        case PipelineMode::Translucent:
            return m_translucentPipeline ? m_translucentPipeline.get() : m_translucentPipelineHdrOnly.get();
        case PipelineMode::Water:
            return m_waterVertexPipelines[normals ? 4u : 0u].get();
        default:
            return nullptr;
    }
}

const vk::Pipeline* MeshPass::pipeline(PipelineMode mode) const noexcept {
    return pipelineForMode(mode);
}

std::size_t MeshPass::opaquePipelineCount() const noexcept {
    std::size_t count = 0;
    for (const auto& p : m_extendedOpaque.variants) if (p) ++count;
    for (const auto& p : m_coreOpaque.variants) if (p) ++count;
    for (const auto& p : m_extendedMasked.variants) if (p) ++count;
    for (const auto& p : m_coreMasked.variants) if (p) ++count;
    for (const auto& p : m_implicitOpaque.variants) if (p) ++count;
    for (const auto& p : m_digitalOpaque.variants) if (p) ++count;
    return count;
}

std::size_t MeshPass::selectedOpaqueAlphaMaskPipelineCount() const noexcept {
    if (!m_cfg.opaqueAlphaMaskRecipeSelection) return 0;
    std::size_t count = 0;
    for (const auto& p : m_extendedMasked.variants) if (p) ++count;
    for (const auto& p : m_coreMasked.variants) if (p) ++count;
    return count;
}

std::size_t MeshPass::selectedOpaqueSolidPipelineCount() const noexcept {
    if (!m_cfg.opaqueSolidRecipeSelection) return 0;
    std::size_t count = 0;
    for (const auto& p : m_extendedOpaque.variants) if (p) ++count;
    for (const auto& p : m_coreOpaque.variants) if (p) ++count;
    return count;
}

OrdinaryOpaqueShaderArtifacts MeshPass::ordinaryOpaqueShaderArtifacts() const {
    return m_ordinaryOpaqueArtifacts;
}

MeshShaderArtifacts MeshPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

MeshPass::RecipePreparation MeshPass::prepareRecipes(
    std::span<const RecipeRequest> requests, std::uint32_t /*maxNewPipelines*/) {
    RecipePreparation prep;
    if ((m_cfg.opaqueSolidRecipeSelection || m_cfg.opaqueAlphaMaskRecipeSelection) &&
        requests.size() > kMaxPreparedRecipes) {
        prep.diagnostic = "mesh recipe request exceeds finite capacity";
        return prep;
    }
    prep.readiness = RecipeReadiness::Ready;
    FrameRenderPlan plan{};
    plan.writeNormalGBuffer = m_cfg.writeNormalGBufferConstraint.value_or(false);
    const auto evidenceFor = [this, &plan](const RecipeRequest& request, const vk::Pipeline* pipeline) {
        RecipeEvidence evidence{};
        evidence.request = request;
        evidence.writeNormalGBuffer = plan.writeNormalGBuffer;
        evidence.terrainLayers = m_cfg.terrainLayersEnabled && !request.compact &&
            !request.waterVertex && (request.surface == MeshSurfacePass::Opaque ||
            (m_cfg.planarReflectionOnly && request.surface == MeshSurfacePass::OpaqueAlphaMask));
        if (m_literalRegistry) {
            const auto it = std::find_if(m_literalRegistry->begin(), m_literalRegistry->end(),
                [pipeline](const LiteralRecipe& recipe) { return recipe.pipeline == pipeline; });
            if (it != m_literalRegistry->end()) {
                evidence.vertexPath = it->info.vertexShaderPath;
                evidence.fragmentPath = it->info.fragmentShaderPath;
                evidence.shaders = pipeline->shaderContentIdentity();
                evidence.loadedIdentityVerified = evidence.shaders.valid();
                evidence.terrainLayers = it->terrainLayers;
                evidence.writeNormalGBuffer = !it->info.additionalColorFormats.empty();
                evidence.coreMaterial = it->info.fragmentShaderPath.find(".MGFX_MESH_CORE_MATERIAL_1.") != std::string::npos;
            }
        }
        return evidence;
    };
    for (const auto& req : requests) {
        if (m_cfg.planarReflectionOnly) {
            const std::size_t slot = (req.compact ? 2u : 0u) | (req.doubleSided ? 1u : 0u);
            const auto* clippedSolid = req.reflectionClip && req.surface == MeshSurfacePass::Opaque &&
                !req.waterVertex ? m_reflectionSolidPipelines[slot].get() : nullptr;
            const auto* clippedFallback = !req.reflectionClip && req.surface == MeshSurfacePass::OpaqueAlphaMask &&
                req.doubleSided && !req.waterVertex ? m_reflectionFallbackPipelines[req.compact ? 1u : 0u].get() : nullptr;
            if (!clippedSolid && !clippedFallback) {
                prep.readiness = RecipeReadiness::Refused;
                prep.diagnostic = "requested reflection clip recipe is unavailable";
                prep.recipes.clear();
                return prep;
            }
            prep.recipes.push_back(evidenceFor(req, clippedSolid ? clippedSolid : clippedFallback));
            continue;
        }
#if !MGFX_ENABLE_IMPLICIT_GBUFFER
        if (req.surface == MeshSurfacePass::OpaqueImplicitGBuffer) {
            prep.readiness = RecipeReadiness::Refused;
            prep.diagnostic = "implicit G-buffer mesh requires MGFX_ENABLE_IMPLICIT_GBUFFER=ON";
            prep.recipes.clear();
            return prep;
        }
#endif
        const auto* pipeline = meshPipelineFor(req.surface, req.doubleSided, plan, req.compact,
                             MaterialExecutionClass::ExtendedPbr, req.waterVertex);
        if (req.reflectionClip || !pipeline) {
            prep.readiness = RecipeReadiness::Refused;
            prep.diagnostic = "requested mesh recipe is unavailable for this generation";
            prep.recipes.clear();
            return prep;
        }
        const bool selectedMask = m_cfg.opaqueAlphaMaskRecipeSelection &&
            req.surface == MeshSurfacePass::OpaqueAlphaMask;
        const bool selectedSolid = m_cfg.opaqueSolidRecipeSelection &&
            req.surface == MeshSurfacePass::Opaque;
        if (selectedMask || selectedSolid) {
            for (bool normals : {false, true}) {
                if ((m_cfg.directOutput && normals) ||
                    (m_cfg.writeNormalGBufferConstraint && normals != *m_cfg.writeNormalGBufferConstraint)) continue;
                auto selectedPlan = plan;
                selectedPlan.writeNormalGBuffer = normals;
                for (bool coreMaterial : {false, true}) {
                    const auto* selected = meshPipelineFor(req.surface, req.doubleSided, selectedPlan,
                        req.compact, coreMaterial ? MaterialExecutionClass::CorePbr : MaterialExecutionClass::ExtendedPbr,
                        req.waterVertex);
                    if (!selected) {
                        prep.readiness = RecipeReadiness::Refused;
                        prep.diagnostic = selectedMask
                            ? "requested mesh mask recipe is unavailable for this generation"
                            : "requested mesh solid recipe is unavailable for this generation";
                        prep.recipes.clear();
                        return prep;
                    }
                    auto evidence = evidenceFor(req, selected);
                    const bool terrain = selectedSolid && m_cfg.terrainLayersEnabled &&
                        !coreMaterial && !req.compact;
                    const FragmentOutputSpecialization values(m_cfg.directTonemapCurve, false, terrain,
                        m_cfg.directOutput && m_cfg.shadowCascadeCount == 1u);
                    const auto specialization = values.meshInfo();
                    const auto info = opaquePipelineCreateInfo(m_cfg, m_cfg.hdrFormat, m_cfg.depthFormat,
                        coreMaterial, selectedMask, false, normals, req.compact, req.doubleSided, specialization);
                    evidence.vertexPath = info.vertexShaderPath;
                    evidence.fragmentPath = info.fragmentShaderPath;
                    evidence.shaders = selected->shaderContentIdentity();
                    evidence.loadedIdentityVerified = evidence.shaders.valid();
                    evidence.terrainLayers = terrain;
                    evidence.coreMaterial = coreMaterial;
                    evidence.writeNormalGBuffer = normals;
                    prep.recipes.push_back(std::move(evidence));
                }
            }
            continue;
        }
        prep.recipes.push_back(evidenceFor(req, pipeline));
    }
    return prep;
}

std::uint32_t MeshPass::opaqueSolidRecipeLanes() const noexcept {
    return m_cfg.opaqueSolidRecipeSelection ? m_cfg.opaqueSolidRecipeSelection->lanes : 0u;
}

MeshPass::OpaqueSolidPreparationPlan MeshPass::prepareOpaqueSolidRecipes(
        std::span<const RecipeRequest> requests, std::uint32_t maxNewPipelines,
        OpaqueSolidPreparationStrategy strategy) const {
    OpaqueSolidPreparationPlan plan{};
    plan.owner = this;
    plan.revision = m_literalRegistryRevision;
    auto& result = plan.preparation;
    if (!m_cfg.opaqueSolidRecipeSelection || m_cfg.planarReflectionOnly ||
        m_cfg.allowLiteralReload || !m_cfg.allowColdSolidPreparation || !m_literalRegistry || !m_ctx ||
        m_ctx->device().logical() == VK_NULL_HANDLE || m_sharedPipelineLayout == VK_NULL_HANDLE ||
        m_cfg.viewSetLayout == VK_NULL_HANDLE || m_cfg.materialSetLayout == VK_NULL_HANDLE ||
        m_preparedPipelineGeneration || requests.size() > kMaxPreparedRecipes ||
        m_literalRegistryRevision == std::numeric_limits<std::uint64_t>::max() ||
        (strategy != OpaqueSolidPreparationStrategy::ExperimentalRequests &&
         strategy != OpaqueSolidPreparationStrategy::CompiledDemand)) {
        result.diagnostic = "opaque solid preparation is unavailable for this generation";
        return plan;
    }
    std::uint32_t requestedLanes = 0;
    for (const auto& request : requests) {
        if (request.surface != MeshSurfacePass::Opaque || request.waterVertex ||
            request.reflectionClip || (request.compact && !m_cfg.compactInstancePipelines)) {
            result.diagnostic = "unsupported opaque solid recipe request";
            return plan;
        }
        requestedLanes |= 1u << ((request.compact ? 2u : 0u) | (request.doubleSided ? 1u : 0u));
    }
    plan.lanes = opaqueSolidRecipeLanes() | requestedLanes;
    const auto admitsLayout = [this](bool normals) {
        return !(m_cfg.directOutput && normals) &&
            (!m_cfg.writeNormalGBufferConstraint || normals == *m_cfg.writeNormalGBufferConstraint);
    };
    const std::uint32_t layoutCount = static_cast<std::uint32_t>(admitsLayout(false)) +
                                      static_cast<std::uint32_t>(admitsLayout(true));
    plan.rebuildBudget = std::max(m_cfg.opaqueSolidRecipeSelection->maxNewPipelines,
        2u * layoutCount * static_cast<std::uint32_t>(std::popcount(plan.lanes)));
    std::uint32_t needed = 0;
    for (std::size_t key = 0; key < OpaquePipelineFamily::kVariantCount; ++key) {
        if (!(requestedLanes & (1u << (key & 3u))) || !admitsLayout((key & 4u) != 0u)) continue;
        if (!m_extendedOpaque.variants[key]) ++needed;
        if (!m_coreOpaque.variants[key]) ++needed;
    }
    if (needed > maxNewPipelines) {
        result.readiness = RecipeReadiness::Pending;
        result.diagnostic = "opaque solid preparation exceeds pipeline budget";
        return plan;
    }

    struct Observation {
        std::string path;
        VkShaderStageFlagBits stage;
        ShaderModuleContentIdentity identity;
    };
    struct Entry {
        std::size_t key;
        bool core;
        RecipeEvidence evidence;
        std::size_t registryIndex = 0;
    };
    std::vector<Observation> observations;
    std::vector<Entry> entries;
    const auto same = [](const ShaderModuleContentIdentity& a, const ShaderModuleContentIdentity& b) {
        return a.valid() && b.valid() && a.byteCount == b.byteCount && a.sha256 == b.sha256;
    };
    try {
        const auto observe = [&](const std::string& path, VkShaderStageFlagBits stage, bool repeat) {
            auto it = std::find_if(observations.begin(), observations.end(), [&](const Observation& value) {
                return value.stage == stage && value.path == path;
            });
            if (it != observations.end() && !repeat) return it->identity;
            const auto identity = vk::inspectShaderFile(m_ctx->resolveShaderPath(path).string(), stage);
            if (it != observations.end()) {
                if (!same(it->identity, identity))
                    throw std::runtime_error("mesh shader changed during opaque solid inspection");
            } else {
                observations.push_back({path, stage, identity});
            }
            return identity;
        };
        const auto inspectEntry = [&](std::size_t key, bool core, bool repeat) {
            const bool normals = (key & 4u) != 0u;
            const bool compact = (key & 2u) != 0u;
            const bool sided = (key & 1u) != 0u;
            const bool terrain = m_cfg.terrainLayersEnabled && !core && !compact;
            const FragmentOutputSpecialization values(m_cfg.directTonemapCurve, false, terrain,
                m_cfg.directOutput && m_cfg.shadowCascadeCount == 1u);
            const auto specialization = values.meshInfo();
            const auto info = opaquePipelineCreateInfo(m_cfg, m_cfg.hdrFormat, m_cfg.depthFormat,
                core, false, false, normals, compact, sided, specialization);
            RecipeEvidence evidence{};
            evidence.request = {MeshSurfacePass::Opaque, sided, compact, false, false};
            evidence.vertexPath = info.vertexShaderPath;
            evidence.fragmentPath = info.fragmentShaderPath;
            evidence.shaders.vertex = observe(info.vertexShaderPath, VK_SHADER_STAGE_VERTEX_BIT, repeat);
            evidence.shaders.fragment = observe(info.fragmentShaderPath, VK_SHADER_STAGE_FRAGMENT_BIT, repeat);
            evidence.terrainLayers = terrain;
            evidence.coreMaterial = core;
            evidence.writeNormalGBuffer = normals;
            const auto& existing = core ? m_coreOpaque.variants[key] : m_extendedOpaque.variants[key];
            if (existing) {
                const auto& loaded = existing->shaderContentIdentity();
                if (!same(evidence.shaders.vertex, loaded.vertex) ||
                    !same(evidence.shaders.fragment, loaded.fragment))
                    throw std::runtime_error("existing opaque solid shader identity differs from disk");
                evidence.loadedIdentityVerified = true;
            }
            return evidence;
        };

        // The donor-shaped path walks every bounded request, even duplicates.
        // The compiled path constructs the same canonical set from a lane mask.
        if (strategy == OpaqueSolidPreparationStrategy::ExperimentalRequests) {
            for (const auto& request : requests) {
                const std::size_t lane = (request.compact ? 2u : 0u) | (request.doubleSided ? 1u : 0u);
                for (bool normals : {false, true}) {
                    if (!admitsLayout(normals)) continue;
                    const std::size_t key = lane | (normals ? 4u : 0u);
                    for (bool core : {false, true}) (void)inspectEntry(key, core, true);
                }
            }
        }
        // Verify every already-committed solid sibling against current bytes,
        // including lanes not explicitly requested by this transaction.
        for (std::size_t key = 0; key < OpaquePipelineFamily::kVariantCount; ++key) {
            if (!(opaqueSolidRecipeLanes() & (1u << (key & 3u))) || !admitsLayout((key & 4u) != 0u)) continue;
            if (!m_extendedOpaque.variants[key] || !m_coreOpaque.variants[key])
                throw std::logic_error("committed opaque solid family is incomplete");
            for (bool core : {false, true}) (void)inspectEntry(key, core, false);
        }
        for (std::size_t key = 0; key < OpaquePipelineFamily::kVariantCount; ++key) {
            if (!(requestedLanes & (1u << (key & 3u))) || !admitsLayout((key & 4u) != 0u)) continue;
            for (bool core : {false, true}) entries.push_back({key, core, inspectEntry(key, core, false), 0});
        }

        // Every retained family sharing an observed module must have loaded
        // exactly these bytes, including masks and other eager families.
        for (const auto& recipe : *m_literalRegistry) {
            if (!recipe.pipeline) throw std::logic_error("mesh identity registry has no pipeline");
            const auto& loaded = recipe.pipeline->shaderContentIdentity();
            for (const auto& observation : observations) {
                if (observation.stage == VK_SHADER_STAGE_VERTEX_BIT &&
                    observation.path == recipe.info.vertexShaderPath &&
                    !same(observation.identity, loaded.vertex))
                    throw std::runtime_error("committed mesh vertex shader differs from requested bytes");
                if (observation.stage == VK_SHADER_STAGE_FRAGMENT_BIT &&
                    observation.path == recipe.info.fragmentShaderPath &&
                    !same(observation.identity, loaded.fragment))
                    throw std::runtime_error("committed mesh fragment shader differs from requested bytes");
            }
        }

        plan.registry = std::make_unique<LiteralRegistry>(*m_literalRegistry);
        plan.registry->reserve(plan.registry->size() + needed);
        plan.artifacts = m_shaderArtifacts;
        plan.ordinaryArtifacts = m_ordinaryOpaqueArtifacts;
        plan.slots.reserve(needed);
        result.recipes.reserve(entries.size());
        for (auto& entry : entries) {
            const auto& current = entry.core ? m_coreOpaque.variants[entry.key] : m_extendedOpaque.variants[entry.key];
            if (!current) {
                const bool normals = (entry.key & 4u) != 0u;
                const bool compact = (entry.key & 2u) != 0u;
                const bool sided = (entry.key & 1u) != 0u;
                const FragmentOutputSpecialization values(m_cfg.directTonemapCurve, false, entry.evidence.terrainLayers,
                    m_cfg.directOutput && m_cfg.shadowCascadeCount == 1u);
                const auto specialization = values.meshInfo();
                LiteralRecipe recipe{};
                recipe.info = opaquePipelineCreateInfo(m_cfg, m_cfg.hdrFormat, m_cfg.depthFormat,
                    entry.core, false, false, normals, compact, sided, specialization);
                recipe.info.fragmentSpecializationInfo = nullptr;
                recipe.terrainLayers = entry.evidence.terrainLayers;
                entry.registryIndex = plan.registry->size();
                plan.registry->push_back(std::move(recipe));
                ++plan.artifacts.pipelineCount;
                ++plan.ordinaryArtifacts.pipelineCount;
                for (const auto* path : {&entry.evidence.vertexPath, &entry.evidence.fragmentPath}) {
                    plan.artifacts.paths.push_back(*path);
                    plan.ordinaryArtifacts.paths.push_back(*path);
                }
            }
            result.recipes.push_back(entry.evidence);
        }
        const auto normalize = [](auto& paths) {
            std::sort(paths.begin(), paths.end());
            paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
        };
        normalize(plan.artifacts.paths);
        normalize(plan.ordinaryArtifacts.paths);

        for (auto& entry : entries) {
            const auto& current = entry.core ? m_coreOpaque.variants[entry.key] : m_extendedOpaque.variants[entry.key];
            if (current) continue;
            const bool normals = (entry.key & 4u) != 0u;
            const bool compact = (entry.key & 2u) != 0u;
            const bool sided = (entry.key & 1u) != 0u;
            const FragmentOutputSpecialization values(m_cfg.directTonemapCurve, false, entry.evidence.terrainLayers,
                m_cfg.directOutput && m_cfg.shadowCascadeCount == 1u);
            const auto specialization = values.meshInfo();
            auto info = opaquePipelineCreateInfo(m_cfg, m_cfg.hdrFormat, m_cfg.depthFormat,
                entry.core, false, false, normals, compact, sided, specialization);
            if (info.vertexShaderPath != entry.evidence.vertexPath ||
                info.fragmentShaderPath != entry.evidence.fragmentPath)
                throw std::logic_error("opaque solid recipe changed before native creation");
            info.retainShaderContentIdentity = true;
            info.maxShaderBytes = vk::kShaderInspectionMaxBytes;
            info.expectedShaderContentIdentity = entry.evidence.shaders;
            auto pipeline = std::make_unique<vk::Pipeline>(*m_ctx, info);
            const auto& loaded = pipeline->shaderContentIdentity();
            if (!same(loaded.vertex, entry.evidence.shaders.vertex) ||
                !same(loaded.fragment, entry.evidence.shaders.fragment))
                throw std::runtime_error("opaque solid native load differs from inspected shader");
            (*plan.registry)[entry.registryIndex].pipeline = pipeline.get();
            plan.slots.push_back({entry.key, entry.core, std::move(pipeline)});
        }
        // Catch changes after an earlier observation, even for already-loaded
        // siblings that did not require native construction in this transaction.
        for (const auto& observation : observations) {
            const auto current = vk::inspectShaderFile(
                m_ctx->resolveShaderPath(observation.path).string(), observation.stage);
            if (!same(observation.identity, current))
                throw std::runtime_error("mesh shader changed during opaque solid preparation");
        }
        for (auto& evidence : result.recipes) evidence.loadedIdentityVerified = true;
        result.newPipelines = static_cast<std::uint32_t>(plan.slots.size());
        result.readiness = RecipeReadiness::Ready;
        plan.ready = true;
    } catch (const vk::VulkanError& error) {
        if (error.result() == VK_ERROR_DEVICE_LOST || error.result() == VK_ERROR_SURFACE_LOST_KHR) throw;
        plan.slots.clear();
        plan.registry.reset();
        result.recipes.clear();
        result.readiness = RecipeReadiness::Refused;
        result.diagnostic = error.what();
    } catch (const std::exception& error) {
        plan.slots.clear();
        plan.registry.reset();
        result.recipes.clear();
        result.readiness = RecipeReadiness::Refused;
        result.diagnostic = error.what();
    }
    return plan;
}

bool MeshPass::canCommitOpaqueSolidRecipes(const OpaqueSolidPreparationPlan& plan) const noexcept {
    if (plan.owner != this || plan.revision != m_literalRegistryRevision || !plan.ready ||
        plan.preparation.readiness != RecipeReadiness::Ready || !m_cfg.opaqueSolidRecipeSelection ||
        m_preparedPipelineGeneration || !plan.registry ||
        m_literalRegistryRevision == std::numeric_limits<std::uint64_t>::max())
        return false;
    for (const auto& slot : plan.slots) {
        if (slot.key >= OpaquePipelineFamily::kVariantCount || !slot.pipeline ||
            (slot.core ? m_coreOpaque.variants[slot.key] : m_extendedOpaque.variants[slot.key])) return false;
    }
    return true;
}

void MeshPass::commitOpaqueSolidRecipes(OpaqueSolidPreparationPlan&& plan) noexcept {
    static_assert(std::is_nothrow_swappable_v<OrdinaryOpaqueShaderArtifacts>);
    static_assert(std::is_nothrow_swappable_v<MeshShaderArtifacts>);
    if (!canCommitOpaqueSolidRecipes(plan)) std::terminate();
    if (!plan.slots.empty()) {
        for (auto& slot : plan.slots) {
            auto& destination = slot.core ? m_coreOpaque.variants[slot.key] : m_extendedOpaque.variants[slot.key];
            destination = std::move(slot.pipeline);
        }
        m_cfg.opaqueSolidRecipeSelection->lanes = plan.lanes;
        m_cfg.opaqueSolidRecipeSelection->maxNewPipelines = plan.rebuildBudget;
        std::swap(m_ordinaryOpaqueArtifacts, plan.ordinaryArtifacts);
        std::swap(m_shaderArtifacts, plan.artifacts);
        m_literalRegistry.swap(plan.registry);
        ++m_literalRegistryRevision;
    }
    plan.ready = false;
    plan.owner = nullptr;
}

std::unique_ptr<vk::Pipeline>* MeshPass::findPipelineSlot(
        const vk::Pipeline* pipeline) noexcept {
    const auto find = [pipeline](auto& slots) -> std::unique_ptr<vk::Pipeline>* {
        for (auto& slot : slots) if (slot.get() == pipeline) return &slot;
        return nullptr;
    };
    for (auto* family : {&m_extendedOpaque, &m_coreOpaque, &m_extendedMasked,
                         &m_coreMasked, &m_implicitOpaque, &m_digitalOpaque})
        if (auto* slot = find(family->variants)) return slot;
    for (auto* slots : {&m_opaqueUnlit, &m_opaqueUnlitRigid32, &m_opaqueUnlitCompact,
                        &m_opaqueUnlitGuide, &m_texturedUnlit, &m_texturedUnlitRigid32,
                        &m_texturedUnlitCompact, &m_translucentUnlit, &m_coreOpaqueRigid32,
                        &m_extendedOpaqueRigid32, &m_coreMaskedRigid32, &m_extendedMaskedRigid32,
                        &m_reflectionFallbackPipelines})
        if (auto* slot = find(*slots)) return slot;
    if (auto* slot = find(m_translucentMasked)) return slot;
    for (auto* slots : {&m_opaqueUnlitAffine64, &m_texturedUnlitAffine64,
                        &m_texturedUnlitArrayAffine64,
                        &m_coreOpaqueAffine64, &m_extendedOpaqueAffine64,
                        &m_coreMaskedAffine64, &m_extendedMaskedAffine64,
                        &m_coreOpaqueArrayAffine64})
        if (auto* slot = find(*slots)) return slot;
    if (auto* slot = find(m_waterVertexPipelines)) return slot;
    if (auto* slot = find(m_reflectionSolidPipelines)) return slot;
    for (auto* slot : {&m_translucentPipeline, &m_translucentPipelineDoubleSided,
                       &m_translucentPipelineHdrOnly, &m_translucentPipelineHdrOnlyDoubleSided})
        if (slot->get() == pipeline) return slot;
    return nullptr;
}

MeshPass::RecipeRequest MeshPass::requestForPipeline(const vk::Pipeline* pipeline) const noexcept {
    for (auto* family : {&m_extendedOpaque, &m_coreOpaque, &m_extendedMasked,
                         &m_coreMasked, &m_implicitOpaque, &m_digitalOpaque}) {
        for (std::size_t i = 0; i < family->variants.size(); ++i) {
            if (family->variants[i].get() != pipeline) continue;
            const auto surface = family == &m_implicitOpaque ? MeshSurfacePass::OpaqueImplicitGBuffer
                : (family == &m_extendedMasked || family == &m_coreMasked)
                    ? MeshSurfacePass::OpaqueAlphaMask : MeshSurfacePass::Opaque;
            return {surface, (i & 1u) != 0u, (i & 2u) != 0u, false, false};
        }
    }
    for (std::size_t i = 0; i < m_reflectionSolidPipelines.size(); ++i)
        if (m_reflectionSolidPipelines[i].get() == pipeline)
            return {MeshSurfacePass::Opaque, (i & 1u) != 0u, (i & 2u) != 0u, false, true};
    for (std::size_t i = 0; i < m_reflectionFallbackPipelines.size(); ++i)
        if (m_reflectionFallbackPipelines[i].get() == pipeline)
            return {MeshSurfacePass::OpaqueAlphaMask, true, i != 0u, false, false};
    for (std::size_t i = 0; i < m_waterVertexPipelines.size(); ++i)
        if (m_waterVertexPipelines[i].get() == pipeline)
            return {(i & 2u) ? MeshSurfacePass::TranslucentAlphaMask : MeshSurfacePass::Translucent,
                    (i & 1u) != 0u, false, true, false};
    for (std::size_t i = 0; i < m_translucentMasked.size(); ++i)
        if (m_translucentMasked[i].get() == pipeline)
            return {MeshSurfacePass::TranslucentAlphaMask, (i & 1u) != 0u, false, false, false};
    for (std::size_t i = 0; i < 4; ++i) {
        if (m_coreMaskedAffine64[i].get() == pipeline || m_extendedMaskedAffine64[i].get() == pipeline)
            return {MeshSurfacePass::OpaqueAlphaMask, (i & 1u) != 0u, false, false, false};
        if (m_coreOpaqueAffine64[i].get() == pipeline || m_extendedOpaqueAffine64[i].get() == pipeline ||
            m_coreOpaqueArrayAffine64[i].get() == pipeline ||
            m_opaqueUnlitAffine64[i].get() == pipeline || m_texturedUnlitAffine64[i].get() == pipeline ||
            m_texturedUnlitArrayAffine64[i].get() == pipeline)
            return {MeshSurfacePass::Opaque, (i & 1u) != 0u, false, false, false};
    }
    for (std::size_t i = 0; i < 2; ++i) {
        if (m_translucentUnlit[i].get() == pipeline)
            return {MeshSurfacePass::Translucent, i != 0u, false, false, false};
        if (m_coreMaskedRigid32[i].get() == pipeline || m_extendedMaskedRigid32[i].get() == pipeline)
            return {MeshSurfacePass::OpaqueAlphaMask, i != 0u, false, false, false};
        if (m_opaqueUnlitCompact[i].get() == pipeline || m_texturedUnlitCompact[i].get() == pipeline)
            return {MeshSurfacePass::Opaque, i != 0u, true, false, false};
        if (m_opaqueUnlit[i].get() == pipeline || m_opaqueUnlitRigid32[i].get() == pipeline ||
            m_opaqueUnlitGuide[i].get() == pipeline ||
            m_texturedUnlit[i].get() == pipeline || m_texturedUnlitRigid32[i].get() == pipeline ||
            m_coreOpaqueRigid32[i].get() == pipeline || m_extendedOpaqueRigid32[i].get() == pipeline)
            return {MeshSurfacePass::Opaque, i != 0u, false, false, false};
    }
    const bool sided = m_translucentPipelineDoubleSided.get() == pipeline ||
        m_translucentPipelineHdrOnlyDoubleSided.get() == pipeline;
    return {MeshSurfacePass::Translucent, sided, false, false, false};
}

MeshPass::LiteralReloadPlan MeshPass::inspectLiteralReload() const {
    LiteralReloadPlan plan{};
    plan.owner = this;
    plan.revision = m_literalRegistryRevision;
    auto& result = plan.preparation;
    if (!m_cfg.allowLiteralReload || !m_literalRegistry || !m_ctx) {
        result.diagnostic = "mesh literal authoring was not enabled at construction";
        return plan;
    }
    if (m_literalRegistryRevision == std::numeric_limits<std::uint64_t>::max()) {
        result.diagnostic = "mesh literal recipe revision exhausted";
        return plan;
    }
    const auto same = [](const ShaderModuleContentIdentity& a, const ShaderModuleContentIdentity& b) {
        return a.valid() && b.valid() && a.byteCount == b.byteCount && a.sha256 == b.sha256;
    };
    try {
        for (std::size_t key = 0; key < m_literalRegistry->size(); ++key) {
            const auto& recipe = (*m_literalRegistry)[key];
            if (!recipe.pipeline || !recipe.pipeline->hasAuthoringBaseline() ||
                !const_cast<MeshPass*>(this)->findPipelineSlot(recipe.pipeline))
                throw std::logic_error("mesh literal registry lacks a loaded baseline");
            const auto inspected = recipe.pipeline->inspectLiteralReload(
                recipe.info.vertexShaderPath, recipe.info.fragmentShaderPath, 1024u * 1024u);
            for (const auto& previous : result.recipes) {
                if ((previous.vertexPath == recipe.info.vertexShaderPath &&
                     !same(previous.shaders.vertex, inspected.vertex)) ||
                    (previous.fragmentPath == recipe.info.fragmentShaderPath &&
                     !same(previous.shaders.fragment, inspected.fragment)))
                    throw std::runtime_error("mesh shader changed between recipe inspections");
            }
            const auto& accepted = recipe.pipeline->shaderContentIdentity();
            const bool changed = !same(inspected.vertex, accepted.vertex) ||
                                 !same(inspected.fragment, accepted.fragment);
            RecipeEvidence evidence{};
            evidence.request = requestForPipeline(recipe.pipeline);
            evidence.vertexPath = recipe.info.vertexShaderPath;
            evidence.fragmentPath = recipe.info.fragmentShaderPath;
            evidence.shaders = inspected;
            evidence.loadedIdentityVerified = !changed;
            evidence.replacementRequired = changed;
            evidence.terrainLayers = recipe.terrainLayers;
            evidence.coreMaterial = recipe.info.fragmentShaderPath.find(".MGFX_MESH_CORE_MATERIAL_1.") != std::string::npos;
            evidence.writeNormalGBuffer = !recipe.info.additionalColorFormats.empty();
            result.recipes.push_back(std::move(evidence));
            if (changed) plan.changedSlots.push_back({key, recipe.pipeline, inspected});
        }
        result.newPipelines = static_cast<std::uint32_t>(plan.changedSlots.size());
        result.contentChanged = !plan.changedSlots.empty();
        result.readiness = RecipeReadiness::Ready;
    } catch (const std::exception& error) {
        plan.changedSlots.clear();
        result.recipes.clear();
        result.diagnostic = error.what();
    }
    return plan;
}

std::unique_ptr<MeshPass> MeshPass::buildLiteralReload(const LiteralReloadPlan& plan) const {
    if (plan.owner != this || plan.revision != m_literalRegistryRevision ||
        plan.preparation.readiness != RecipeReadiness::Ready || !m_literalRegistry ||
        plan.changedSlots.empty() || plan.changedSlots.size() > kMaxLiteralReloadSlots)
        throw std::logic_error("stale or invalid mesh literal reload plan");
    auto candidate = std::unique_ptr<MeshPass>(new MeshPass(m_ctx, m_cfg, m_sharedPipelineLayout));
    candidate->m_literalCandidateSlots.reserve(plan.changedSlots.size());
    for (const auto& entry : plan.changedSlots) {
        if (entry.key >= m_literalRegistry->size())
            throw std::logic_error("mesh literal slot key is invalid");
        const auto& recipe = (*m_literalRegistry)[entry.key];
        if (recipe.pipeline != entry.baseline || !entry.baseline)
            throw std::logic_error("mesh literal baseline changed after inspection");
        auto info = recipe.info;
        VkSpecializationInfo specialization{};
        if (!recipe.specializationEntries.empty()) {
            specialization.mapEntryCount = static_cast<std::uint32_t>(recipe.specializationEntries.size());
            specialization.pMapEntries = recipe.specializationEntries.data();
            specialization.dataSize = recipe.specializationData.size();
            specialization.pData = recipe.specializationData.data();
            info.fragmentSpecializationInfo = &specialization;
        }
        info.authoringBaseline = entry.baseline;
        info.expectedShaderContentIdentity = entry.shaders;
        auto pipeline = std::make_unique<vk::Pipeline>(*m_ctx, info);
        candidate->m_literalCandidateSlots.push_back({entry.key, entry.baseline, std::move(pipeline)});
    }
    return candidate;
}

void MeshPass::swapLiteralReloadPipelines(MeshPass& candidate) noexcept {
    for (auto& replacement : candidate.m_literalCandidateSlots) {
        if (!m_literalRegistry || replacement.key >= m_literalRegistry->size() ||
            (*m_literalRegistry)[replacement.key].pipeline != replacement.baseline)
            std::terminate();
        auto* slot = findPipelineSlot(replacement.baseline);
        if (!slot || !replacement.pipeline) std::terminate();
        slot->swap(replacement.pipeline);
        (*m_literalRegistry)[replacement.key].pipeline = slot->get();
    }
    ++m_literalRegistryRevision;
}

bool MeshPass::reflectionSolidVertexClipAvailable() const noexcept {
    return std::any_of(m_reflectionSolidPipelines.begin(), m_reflectionSolidPipelines.end(),
                       [](const auto& p) { return bool(p); });
}

std::uint32_t MeshPass::reflectionClipFallbackRecipes() const noexcept {
    return static_cast<std::uint32_t>(std::count(m_reflectionClipRecipeFailed.begin(),
                                                m_reflectionClipRecipeFailed.end(), true));
}

const vk::Pipeline* MeshPass::reflectionSolidPipelineFor(bool doubleSided, bool compact) const {
    const std::size_t slot = (compact ? 2u : 0u) | (doubleSided ? 1u : 0u);
    return m_reflectionSolidPipelines[slot].get();
}

void MeshPass::playbackPlanarReflection(VkCommandBuffer cmd, VkDescriptorSet viewSet,
        std::span<const Drawable::Item> items, const VkExtent2D& extent,
        MaterialLibrary* materialLibrary, bool shadowsEnabled) {
    for (bool masked : {false, true}) {
        for (bool compact : {false, true}) {
            for (bool doubleSided : {false, true}) {
                const vk::Pipeline* p = nullptr;
                bool vertexClipped = false;
                DrawBindingState state{};
                for (std::uint32_t i = 0; i < items.size(); ++i) {
                    const auto& it = items[i];
                    if (it.translucent || it.waterVertex ||
                        it.executionClass == MaterialExecutionClass::DigitalPanel ||
                        it.executionClass == MaterialExecutionClass::OpaqueUnlitGuide ||
                        !(it.viewMask & kDrawViewReflection) ||
                        it.isCompact != compact || it.doubleSided != doubleSided ||
                        it.alphaTestedShadow != masked ||
                        it.renderMode == pbr::RenderMode::ImplicitGBufferInjection) continue;
                    if (!p) {
                        if (!masked) {
                            p = reflectionSolidPipelineFor(doubleSided, compact);
                            vertexClipped = p != nullptr;
                        }
                        if (!p) p = m_reflectionFallbackPipelines[compact ? 1u : 0u].get();
                        if (!p) throw std::invalid_argument("reflection mesh recipe is unavailable for this draw");
                        p->bindAndSetViewport(cmd, extent, VkOffset2D{0, 0});
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                p->layout(), 0, 1, &viewSet, 0, nullptr);
                    }
                    const auto flags = (shadowsEnabled ? 0u : pbr::kFeatureFlagNoShadows) |
                        ((!vertexClipped && !doubleSided) ? pbr::kFeatureFlagReflectionSingleSided : 0u);
                    auto reflectedItem = it;
                    reflectedItem.featureFlags &= ~(pbr::kFeatureFlagPlanarReflection |
                        pbr::kFeatureFlagRefraction | pbr::kFeatureFlagReflectionSingleSided);
                    recordItemDrawWithState(cmd, reflectedItem, p->layout(), MaterialBinding::Descriptor,
                                            0, 0, flags, materialLibrary, state, false);
                }
            }
        }
    }
}
} // namespace mgfx
