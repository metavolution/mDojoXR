#include "mgfx/procedural2B/worlds/ArchiveWoodSurfaces.h"

#include <array>
#include <cmath>
#include <string>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"

namespace mgfx::procedural2B::worlds {

scene::MaterialIndex addArchiveWoodMaterial(SceneCompiler& compiler, std::uint64_t seed,
                                            ArchiveWoodTone tone) {
    math::vec3 light, dark;
    const char* name = nullptr;
    switch (tone) {
    case ArchiveWoodTone::WarmPanel:
        light = {0.54f, 0.245f, 0.095f};
        dark = {0.21f, 0.075f, 0.024f};
        name = "archive_warm_timber_panel_v1";
        break;
    case ArchiveWoodTone::DarkFrame:
        light = {0.29f, 0.12f, 0.045f};
        dark = {0.085f, 0.028f, 0.009f};
        name = "archive_dark_timber_frame_v1";
        break;
    default:
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "unknown archive timber tone");
    }

    // Respect a caller's tighter realization envelope instead of rounding it up.
    const auto cap = compiler.budget().baseTileResolution;
    if (cap < 128u)
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget,
            "archive timber requires a tile resolution of at least 128");
    const auto resolution = cap >= 256u && compiler.budget().tier != PerformanceTier::Low ? 256u : 128u;
    const std::size_t requiredTextureBytes = resolution == 256u ? 1'048'572u : 262'140u;
    if (requiredTextureBytes > compiler.budget().maxTextureBytes)
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget,
            "archive timber mipmaps exceed the domain texture allowance");
    surfaces::TextureBakeParams bake{};
    bake.width = bake.height = resolution;
    bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    bake.seamlessWrap = false; // grain is clamped to each mapped box face
    bake.samplesPerAxis = 1u;
    bake.normalHeightScale = 2.5f;
    bake.toksvigStrength = 0.65f;
    bake.bakeBaseColor = bake.bakeNormal = bake.bakeOrm = bake.bakeNormalAndOrm = true;
    // The existing baker checks this conservative working-set cap before any
    // sample allocation. It excludes compiler-owned payloads and GPU staging.
    bake.maxWorkingBytes = 16ull * 1024ull * 1024ull;

    const SeedTree grain = SeedTree(seed).child(name);
    const auto evaluator = surfaces::makeTimberWithInlayEvaluator(
        light, dark, math::vec3(0.0f), grain, nullptr, {-1.0f,-1.0f}, {1.0f,1.0f}, 0.70f);
    const auto baked = surfaces::bakeProceduralTextureSet(evaluator, bake);
    const auto maps = surfaces::registerBakedTextures(compiler,
        std::string("procedural2B://archive/wood/v1/") + name + "/" + std::to_string(seed), baked, false);
    if (maps.baseColorTex == scene::kNoTexture || maps.normalTex == scene::kNoTexture ||
        maps.ormTex == scene::kNoTexture)
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget,
            "archive timber textures could not be registered");

    SemanticMaterialSpec spec{};
    spec.name = name;
    spec.role = SemanticMaterialRole::PrimaryDielectric;
    // ORM green already contains the intended roughness; this factor must be
    // one so the renderer does not unintentionally polish the timber.
    spec.roughnessFactor = 1.0f;
    spec.metallicFactor = 0.0f;
    spec.baseColorTex = maps.baseColorTex;
    spec.normalTex = maps.normalTex;
    spec.metallicRoughnessTex = maps.ormTex;
    spec.occlusionTex = maps.ormTex;
    return compiler.addSemanticMaterial(spec);
}

void mapArchiveWoodBoxUV(scene::MeshData& box) {
    if (box.vertices.size() != 24u || box.indices.size() != 36u)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput,
            "archive timber UV mapping requires one architectural box");
    std::array<math::vec2, 6> spans{};
    for (std::size_t face = 0; face < spans.size(); ++face) {
        const auto base = face * 4u;
        const auto u = box.vertices[base + 2u].uv.x;
        const auto v = box.vertices[base + 2u].uv.y;
        if (!std::isfinite(u) || !std::isfinite(v) || u <= 0.0f || v <= 0.0f ||
            box.vertices[base].uv != math::vec2(0.0f,0.0f) ||
            box.vertices[base + 1u].uv != math::vec2(u,0.0f) ||
            box.vertices[base + 3u].uv != math::vec2(0.0f,v))
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput,
                "archive timber box has unsupported UV layout");
        spans[face] = {u,v};
    }
    for (std::size_t face = 0; face < spans.size(); ++face) {
        const auto base = face * 4u;
        for (std::size_t corner = 0; corner < 4u; ++corner) {
            box.vertices[base + corner].uv.x /= spans[face].x;
            box.vertices[base + corner].uv.y /= spans[face].y;
        }
    }
}

} // namespace mgfx::procedural2B::worlds
