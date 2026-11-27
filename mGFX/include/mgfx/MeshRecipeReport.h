#pragma once

#include "mgfx/ShaderContentIdentity.h"
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

namespace mgfx {
enum class MeshRecipeStatus : std::uint8_t { NotRequested, Ready, Pending, Refused };

// DeclaredGeneration retains ordinary construction. The two cold strategies
// admit additive solid lanes at an explicit, externally synchronized boundary.
enum class OpaqueSolidPreparationStrategy : std::uint8_t {
    DeclaredGeneration,
    ExperimentalRequests,
    CompiledDemand,
};

// Paths required by the published ordinary opaque solid and mask pipelines.
// This is a family-level manifest, not a complete MeshPass or Engine closure.
struct OrdinaryOpaqueShaderArtifacts {
    // Native slots can share modules (for example single/double sidedness).
    std::uint32_t pipelineCount = 0;
    // Sorted unique logical shaders/...spv paths, not byte/freshness evidence.
    std::vector<std::string> paths;
};

// Requirements of all committed native pipelines in a MeshPass owner.
// Other renderer passes require additional artifacts.
struct MeshShaderArtifacts {
    std::uint32_t pipelineCount = 0;
    // Sorted unique logical shader paths; not byte or freshness evidence.
    std::vector<std::string> paths;
};

// Immutable ordinary opaque alpha-mask family selection. Each selected lane
// owns both CorePbr and ExtendedPbr pipelines. Bit index is
// (compact ? 2 : 0) | (doubleSided ? 1 : 0); attachment layouts are owner-derived.
struct OpaqueAlphaMaskRecipeSelection {
    std::uint32_t lanes = 0;
    std::uint32_t maxNewPipelines = 8;
};
struct OpaqueAlphaMaskRecipeAssessment {
    MeshRecipeStatus status = MeshRecipeStatus::Refused;
    std::uint32_t requiredPipelines = 0;
};

// Ordinary solid lanes use the same sidedness/instance bit mapping as masks.
// Every selected lane owns both CorePbr and ExtendedPbr material pipelines.
struct OpaqueSolidRecipeSelection {
    std::uint32_t lanes = 0;
    std::uint32_t maxNewPipelines = 8;
};
struct OpaqueSolidRecipeAssessment {
    MeshRecipeStatus status = MeshRecipeStatus::Refused;
    std::uint32_t requiredPipelines = 0;
};

namespace detail {
struct OpaqueRecipeLaneAssessment {
    MeshRecipeStatus status = MeshRecipeStatus::Refused;
    std::uint32_t requiredPipelines = 0;
};
[[nodiscard]] constexpr OpaqueRecipeLaneAssessment assessOpaqueRecipeLanes(
        std::uint32_t lanes, std::uint32_t maxNewPipelines, bool compactSupported,
        std::uint32_t attachmentLayouts) noexcept {
    if ((lanes & ~0xfU) != 0U ||
        (!compactSupported && (lanes & 0xcU) != 0U) ||
        (attachmentLayouts != 1U && attachmentLayouts != 2U)) {
        return {};
    }
    const auto required = 2U * static_cast<std::uint32_t>(std::popcount(lanes)) *
        attachmentLayouts;
    return {required > maxNewPipelines ? MeshRecipeStatus::Pending : MeshRecipeStatus::Ready,
            required};
}
} // namespace detail

// A cold planning result: Pending does no native work. Construction requires
// Ready; callers can assess/revise the declaration before creating an owner.
[[nodiscard]] constexpr OpaqueAlphaMaskRecipeAssessment assessOpaqueAlphaMaskRecipes(
        OpaqueAlphaMaskRecipeSelection selection, bool compactSupported,
        bool masksSupported, std::uint32_t attachmentLayouts = 1) noexcept {
    if (!masksSupported && selection.lanes != 0U) return {};
    const auto assessment = detail::assessOpaqueRecipeLanes(
        selection.lanes, selection.maxNewPipelines, compactSupported, attachmentLayouts);
    return {assessment.status, assessment.requiredPipelines};
}

[[nodiscard]] constexpr OpaqueSolidRecipeAssessment assessOpaqueSolidRecipes(
        OpaqueSolidRecipeSelection selection, bool compactSupported,
        std::uint32_t attachmentLayouts = 1) noexcept {
    const auto assessment = detail::assessOpaqueRecipeLanes(
        selection.lanes, selection.maxNewPipelines, compactSupported, attachmentLayouts);
    return {assessment.status, assessment.requiredPipelines};
}

// Construction-time declared consumers. Selected families declare exact eager
// demand, or an immutable allowed maximum for explicit cold solid preparation.
// Other passes and undeclared dynamically discovered capabilities stay outside.
struct MeshRecipeCapabilities {
    bool enabled = false;
    bool alphaMask = false;
    bool compact = false;
    bool implicit = false;
    bool water = false;
    bool translucentAlphaMask = false;
    bool planarReflection = false;
    // Combined main/reflection literal-reload work budget (up to 160 native
    // slots). Insufficient budget explicitly refuses the whole transaction.
    // Constructor pipeline creation is separate from this authoring budget.
    std::uint32_t maxNewPipelines = 24;
    // Opt in before construction to retain up to 1 MiB of each loaded module.
    bool literalAuthoring = false;
    // Optional layered terrain on canonical, non-skinned opaque meshes.
    // Uses the extended material slots and a cold shader specialization;
    // ordinary construction leaves all additional layer reads disabled.
    bool terrainLayers = false;
    // Opt in to immutable construction selection for ordinary opaque masks.
    // alphaMask selects both sidedness lanes; compact also selects compact lanes.
    // Unselected families stay eager. This budget does not change literal
    // reload maxNewPipelines or charge existing/eager pipelines to selected work.
    bool selectOpaqueAlphaMaskRecipes = false;
    std::uint32_t maxNewOpaqueAlphaMaskPipelines = 8;
    // Opt in to exact ordinary solid lanes; 0x3 selects full single/double-sided.
    // Bits follow OpaqueSolidRecipeSelection and are independent of compact's
    // other-family declaration. Zero selects no ordinary solid pipelines.
    bool selectOpaqueSolidRecipes = false;
    std::uint32_t opaqueSolidRecipeLanes = 0x3U;
    std::uint32_t maxNewOpaqueSolidPipelines = 8;
    // For cold preparation, opaqueSolidRecipeLanes is the immutable allowed
    // maximum; only initialOpaqueSolidRecipeLanes is constructed initially.
    // Other mesh families keep their construction policy. Literal authoring
    // cannot be combined with cold solid preparation in this bounded API.
    OpaqueSolidPreparationStrategy opaqueSolidPreparation =
        OpaqueSolidPreparationStrategy::DeclaredGeneration;
    std::uint32_t initialOpaqueSolidRecipeLanes = 0;
};

[[nodiscard]] constexpr OpaqueAlphaMaskRecipeSelection declaredOpaqueAlphaMaskRecipes(
        const MeshRecipeCapabilities& capabilities) noexcept {
    return {capabilities.alphaMask ? (capabilities.compact ? 0xfU : 0x3U) : 0U,
            capabilities.maxNewOpaqueAlphaMaskPipelines};
}
[[nodiscard]] constexpr OpaqueSolidRecipeSelection declaredOpaqueSolidRecipes(
        const MeshRecipeCapabilities& capabilities) noexcept {
    return {capabilities.opaqueSolidRecipeLanes, capabilities.maxNewOpaqueSolidPipelines};
}

[[nodiscard]] constexpr OpaqueSolidRecipeSelection initialOpaqueSolidRecipes(
        const MeshRecipeCapabilities& capabilities) noexcept {
    auto selection = declaredOpaqueSolidRecipes(capabilities);
    if (capabilities.opaqueSolidPreparation != OpaqueSolidPreparationStrategy::DeclaredGeneration)
        selection.lanes = capabilities.initialOpaqueSolidRecipeLanes;
    return selection;
}

struct MeshSolidPreparationResult {
    MeshRecipeStatus status = MeshRecipeStatus::Refused;
    std::uint32_t readyLanes = 0;
    // Missing native Core/Extended slots, not the number of requested lanes.
    std::uint32_t requiredPipelines = 0;
    std::uint32_t newPipelines = 0;
    std::string diagnostic;
};
enum class MeshRecipeSurface : std::uint8_t {
    Opaque,
    OpaqueAlphaMask,
    OpaqueImplicitGBuffer,
    Translucent,
    TranslucentAlphaMask,
};
struct MeshRecipeShaderEvidence {
    std::string vertexPath, fragmentPath;
    GraphicsShaderContentIdentity shaders{};
    MeshRecipeSurface surface = MeshRecipeSurface::Opaque;
    bool doubleSided = false;
    bool compact = false;
    bool waterVertex = false;
    bool reflectionClip = false;
    // False means inspected file bytes only. True proves those bytes were
    // loaded by the matching pipeline and the complete family was published.
    bool loadedIdentityVerified = false;
    // Pipeline specialization intent, separate from file-content identity.
    bool terrainLayers = false;
    bool coreMaterial = false;
    bool writeNormalGBuffer = false;
};
struct MeshRecipeFamilyReport {
    MeshRecipeStatus status = MeshRecipeStatus::NotRequested;
    std::uint32_t newPipelines = 0;
    std::vector<MeshRecipeShaderEvidence> shaders;
    std::string diagnostic;
};
struct MeshRecipeReport {
    MeshRecipeCapabilities requested{};
    // Capability/policy result, not a claim that a clipped draw was recorded.
    bool reflectionVertexClipSupported = false;
    MeshRecipeFamilyReport main, reflectionFallback, reflectionClip;
    std::uint64_t mainLateAdmissions = 0, reflectionLateAdmissions = 0;
    // Accepted literal shader generation; zero means uninitialized. Additive
    // preparation preserves it because existing shaders/history do not change.
    std::uint64_t literalGeneration = 0;
    // Committed selected native slots by family, including cold solid additions;
    // separate from the latest preparation work. Zero when selection is disabled.
    std::uint32_t selectedOpaqueAlphaMaskPipelines = 0;
    std::uint32_t selectedOpaqueSolidPipelines = 0;
    // Current admission, distinct from requested.opaqueSolidRecipeLanes when
    // a cold preparation strategy is selected. Never includes pending slots.
    std::uint32_t readyOpaqueSolidRecipeLanes = 0;
};
struct MeshLiteralReloadResult {
    MeshRecipeStatus status = MeshRecipeStatus::Refused;
    std::uint64_t generation = 0;
    std::uint64_t retireAfterSubmission = 0;
    std::string diagnostic;
};
} // namespace mgfx
