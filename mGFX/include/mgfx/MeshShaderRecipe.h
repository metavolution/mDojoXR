#pragma once

#include "mgfx/MeshAmbientProbe.h"
#include "mgfx/TemporalDepthHistory.h"
#include "mgfx/vk/ShaderVariant.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mgfx {

// Bump when the meaning of a recipe or its selected module paths changes.
inline constexpr std::uint32_t kMeshShaderRecipeVersion = 1;

// Construction-only module selection. Pipeline state, formats and specialization
// values are deliberately outside this device-free description.
struct MeshShaderRecipe {
    bool writeNormalGBuffer = false;
    bool writeVelocity = false;
    bool compact = false;
    MeshAmbientProbe ambientProbe = MeshAmbientProbe::Stable;
    bool coreMaterial = false;
    bool fullDirectLighting = false;
    bool directOutput = false;
    bool alphaMask = false;
    bool implicit = false;
    bool waterVertex = false;
    bool rigid32Vertex = false;
    bool affine64Instance = false;
    bool arrayMaterial = false;
    bool reflectionVertexClip = false;
    bool reflectionFragmentClip = false;
    TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
};

struct MeshShaderModules {
    std::string vertex;
    std::string fragment;
};

[[nodiscard]] inline MeshShaderModules meshShaderModules(const MeshShaderRecipe& recipe) {
    if (recipe.writeVelocity && !recipe.writeNormalGBuffer)
        throw std::invalid_argument("mesh velocity requires a normal attachment");
    if (recipe.rigid32Vertex &&
        (recipe.compact || recipe.waterVertex || !recipe.directOutput ||
         recipe.writeNormalGBuffer || recipe.writeVelocity || recipe.reflectionVertexClip ||
         recipe.reflectionFragmentClip || recipe.implicit))
        throw std::invalid_argument("rigid32 vertex requires non-compact direct-output mesh recipe");
    if (recipe.affine64Instance &&
        (recipe.compact || recipe.waterVertex || !recipe.directOutput ||
         recipe.writeNormalGBuffer || recipe.writeVelocity || recipe.reflectionVertexClip ||
         recipe.reflectionFragmentClip || recipe.implicit))
        throw std::invalid_argument("affine64 instance requires non-compact direct-output mesh recipe");
    if (recipe.arrayMaterial &&
        (!recipe.directOutput || !recipe.coreMaterial || !recipe.affine64Instance ||
         recipe.alphaMask || recipe.compact || recipe.waterVertex ||
         recipe.writeNormalGBuffer || recipe.writeVelocity ||
         recipe.reflectionVertexClip || recipe.reflectionFragmentClip || recipe.implicit))
        throw std::invalid_argument("arrayMaterial requires opaque direct-output core-material affine64 mesh recipe");
    if (!validTemporalDepthHistoryMode(recipe.temporalDepthHistoryMode) ||
        (temporalDepthHistoryEnabled(recipe.temporalDepthHistoryMode) && recipe.writeVelocity &&
         (recipe.compact || recipe.directOutput || recipe.alphaMask ||
          recipe.implicit || recipe.waterVertex || recipe.rigid32Vertex ||
          recipe.affine64Instance || recipe.arrayMaterial ||
          recipe.reflectionVertexClip || recipe.reflectionFragmentClip)))
        throw std::invalid_argument("unsupported temporal depth mesh shader recipe");

    // Vertex and fragment feature domains are separate: a fragment-only define
    // on the vertex path would request a nonexistent compiled artifact.
    std::vector<std::pair<std::string, std::string>> vertexDefines = {
        {"MGFX_MESH_STABLE_BASE", "1"},
    };
    if (!recipe.writeVelocity) vertexDefines.emplace_back("MGFX_MESH_WRITE_VELOCITY", "0");
    if (recipe.waterVertex) vertexDefines.emplace_back("MGFX_WATER_COMPACT", "1");
    // Direct output admits only Stage-1 lighting, whose fragment shader does
    // not consume receiver sunlight. Keep the full receiver path for Stage 3.
    if (recipe.directOutput && !recipe.waterVertex)
        vertexDefines.emplace_back("MGFX_MESH_RECEIVER_LIGHTING", "0");
    if (recipe.rigid32Vertex) vertexDefines.emplace_back("MGFX_MESH_RIGID32", "1");
    if (recipe.affine64Instance) vertexDefines.emplace_back("MGFX_MESH_AFFINE64", "1");
    if (recipe.reflectionVertexClip) vertexDefines.emplace_back("MGFX_MESH_REFLECTION_CLIP", "1");

    std::vector<std::pair<std::string, std::string>> fragmentDefines = {
        {"MGFX_MESH_STABLE_BASE", "1"},
        {"MGFX_MESH_LIGHTING_STAGE", "1"},
    };
    if (recipe.ambientProbe != MeshAmbientProbe::Stable) {
        fragmentDefines[1].second = "2";
        if (recipe.ambientProbe != MeshAmbientProbe::EnvironmentFull)
            fragmentDefines.emplace_back("MGFX_MESH_AMBIENT_STAGE", "1");
        fragmentDefines.emplace_back(
            "MGFX_MESH_AMBIENT_PROBE",
            recipe.ambientProbe == MeshAmbientProbe::Zero ? "3"
            : recipe.ambientProbe == MeshAmbientProbe::AnalyticalSky ? "1" : "2");
    } else if (recipe.fullDirectLighting) {
        fragmentDefines[1].second = "3";
    }
    if (recipe.coreMaterial) fragmentDefines.emplace_back("MGFX_MESH_CORE_MATERIAL", "1");
    if (recipe.arrayMaterial) fragmentDefines.emplace_back("MGFX_MESH_ARRAY_MATERIAL", "1");
    if (recipe.writeVelocity && temporalDepthHistoryEnabled(recipe.temporalDepthHistoryMode))
        fragmentDefines.emplace_back("MGFX_TEMPORAL_DEPTH_MODE",
            recipe.temporalDepthHistoryMode == TemporalDepthHistoryMode::PackedMotion ? "1" : "2");
    if (recipe.alphaMask) fragmentDefines.emplace_back("MGFX_MESH_ALPHA_MASK", "1");
    if (recipe.reflectionFragmentClip)
        fragmentDefines.emplace_back("MGFX_MESH_REFLECTION_FRAGMENT_CLIP", "1");
    if (recipe.writeNormalGBuffer && !recipe.writeVelocity)
        fragmentDefines.emplace_back("MGFX_MESH_WRITE_VELOCITY", "0");
    if (recipe.directOutput) {
        if (recipe.writeNormalGBuffer || fragmentDefines[1].second != "1")
            throw std::invalid_argument("direct output requires the Stage-1 HDR-only mesh variant");
        fragmentDefines.emplace_back("MGFX_MESH_DIRECT_OUTPUT", "1");
    }
    MeshShaderModules modules;
    modules.vertex = vk::shaderVariantPath(
        recipe.compact ? "shaders/mesh_compact.vert" : "shaders/mesh.vert", std::move(vertexDefines));
    if (!recipe.writeNormalGBuffer)
        fragmentDefines.emplace_back("MGFX_MESH_WRITE_NORMAL_GBUFFER", "0");
    modules.fragment = vk::shaderVariantPath("shaders/mesh.frag", std::move(fragmentDefines));
    if (recipe.implicit) {
        if (recipe.directOutput || recipe.alphaMask)
            throw std::invalid_argument("implicit mesh requires an unmasked composite recipe");
        std::vector<std::pair<std::string, std::string>> defines{{"MGFX_MESH_STABLE_BASE", "1"}};
        if (!recipe.writeNormalGBuffer) defines.emplace_back("MGFX_MESH_WRITE_NORMAL_GBUFFER", "0");
        if (recipe.writeNormalGBuffer && !recipe.writeVelocity)
            defines.emplace_back("MGFX_MESH_WRITE_VELOCITY", "0");
        modules.fragment = vk::shaderVariantPath("shaders/implicit_gbuffer.frag", std::move(defines));
    }
    return modules;
}

// The main opaque shader families are fixed independently of native pipeline
// ownership. Implicit is omitted when the selected build/route does not admit it.
struct MeshOpaqueShaderFamily {
    bool coreMaterial;
    bool implicit;
};
struct MeshOpaqueShaderFamilies {
    std::array<MeshOpaqueShaderFamily, 3> entries;
    std::size_t count;

    [[nodiscard]] constexpr auto begin() const noexcept { return entries.begin(); }
    [[nodiscard]] constexpr auto end() const noexcept { return entries.begin() + count; }
};
[[nodiscard]] constexpr MeshOpaqueShaderFamilies meshOpaqueShaderFamilies(bool implicitEnabled) noexcept {
    return {{{{false, false}, {true, false}, {false, true}}}, implicitEnabled ? 3u : 2u};
}

// Opaque slots encode attachment, instance ABI and sidedness in bits 2, 1, 0.
// A missing lane mask admits all four instance/sidedness combinations.
inline constexpr std::size_t kMeshOpaqueVariantCount = 8;
struct MeshOpaqueFamilySelection {
    std::optional<bool> writeNormalGBufferConstraint;
    bool directOutput = false;
    bool compactInstancePipelines = false;
    std::optional<std::uint32_t> lanes;
};
struct MeshOpaqueVariant {
    bool writeNormalGBuffer;
    bool compact;
    bool doubleSided;
};
[[nodiscard]] constexpr MeshOpaqueVariant meshOpaqueVariant(std::size_t key) noexcept {
    return {(key & 4u) != 0u, (key & 2u) != 0u, (key & 1u) != 0u};
}
[[nodiscard]] inline bool admitsMeshOpaqueVariant(
        const MeshOpaqueFamilySelection& selection, std::size_t key) noexcept {
    if (key >= kMeshOpaqueVariantCount) return false;
    const auto variant = meshOpaqueVariant(key);
    return !(selection.writeNormalGBufferConstraint &&
             variant.writeNormalGBuffer != *selection.writeNormalGBufferConstraint) &&
           !(selection.directOutput && variant.writeNormalGBuffer) &&
           !(variant.compact && !selection.compactInstancePipelines) &&
           !(selection.lanes && !(*selection.lanes & (1u << (key & 3u))));
}

} // namespace mgfx
