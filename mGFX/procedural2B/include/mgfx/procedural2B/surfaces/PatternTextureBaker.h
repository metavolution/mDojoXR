#pragma once

// Procedural L0 PBR & Linear-`.a` Emissive Texture Baker (`PatternTextureBaker`)
// with Coupled Toksvig Normal-Variance-to-Roughness Mip Filtering.
//
// Produces validated immutable `mgfx::scene::TexturePayload` mip chains:
//   1. `baseColorPayload` (`Rgba8Srgb`): sRGB base color in `.rgb` + strictly
//      linear emissive mask in `.a` (`[GFX-AESTHETIC 6.2]`).
//   2. `normalPayload` (`Rgba8Unorm`): tangent-space normal map derived from
//      height gradients (the default samples once per texel).
//   3. `ormPayload` (`Rgba8Unorm`): glTF-standard Occlusion (R), Toksvig-widened
//      perceptual Roughness (G), Metallic (B). The widening is an approximation.

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternGraph.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::procedural2B::surfaces {

struct SurfaceTexelSample {
    math::vec3 linearAlbedo{0.5f};
    float emissiveMask = 0.0f; // linear [0, 1], stored in baseColor `.a`
    float height = 0.0f;       // meters / normalized relief height for normal derivation
    float roughness = 0.65f;   // perceptual roughness in [0.04, 1.0]
    float metallic = 0.0f;     // [0, 1]
    float ao = 1.0f;           // [0, 1]
};

using SurfaceFieldEvaluator = std::function<SurfaceTexelSample(const math::vec2& uv)>;

enum class TextureDimensionPolicy {
    LegacyClampMinimum, // Retains the original minimum-of-four behavior and odd-size mip reduction.
    RequirePowerOfTwo,  // Dimensions must be powers of two in [4, 2048].
};

enum class TextureBakeCompression : std::uint8_t {
    UncompressedRgba8 = 0,
    MobileAstc4x4Eac  = 1, // Astc4x4Srgb (baseColor) + EacR11G11Unorm (11-bit XY normal) + Astc4x4Unorm (ORME)
    DesktopBc7Bc5     = 2, // Bc7Srgb (baseColor) + Bc5Unorm (XY normal) + Bc7Unorm (ORME)
};

#if defined(__ANDROID__)
inline constexpr TextureBakeCompression kDefaultProceduralBakeCompression =
    TextureBakeCompression::MobileAstc4x4Eac;
#else
inline constexpr TextureBakeCompression kDefaultProceduralBakeCompression =
    TextureBakeCompression::UncompressedRgba8;
#endif

struct TextureBakeParams {
    std::uint32_t width = 256u;
    std::uint32_t height = 256u;
    float normalHeightScale = 2.5f;
    float toksvigStrength = 0.65f; // normal-variance -> roughness widening factor
    bool seamlessWrap = true;
    bool bakeNormalAndOrm = true;
    // Independent output demand; the legacy switch above still disables both maps.
    bool bakeBaseColor = true;
    bool bakeNormal = true;
    bool bakeOrm = true;
    // When `emitOrm == true`, procedural `emissiveMask` relocates to `ORME.a` so
    // `baseColor` can encode as pure opaque 3-channel RGB (`CEM=8` in ASTC 4x4).
    // Set true only when the same `baseColor` texture is shared by an `unlit`
    // (`TexturedUnlit`) material that reads `baseColor.a` without binding `ORME`.
    bool retainEmissiveInBaseColorAlpha = false;
    TextureBakeCompression compression = kDefaultProceduralBakeCompression;
    TextureDimensionPolicy dimensionPolicy = TextureDimensionPolicy::LegacyClampMinimum;
    // Uniform grid per texel axis, 1..4. One preserves the original center sample;
    // larger grids average linear color, height, emission and scalar values.
    std::uint32_t samplesPerAxis = 1u;
    // Bound bake-owned sample, floating mip, packed output and mip-table storage
    // before allocation. Does not include evaluator captures, caller-held cache,
    // task-runtime/allocator overhead or native upload staging.
    std::uint64_t maxWorkingBytes = 1024ull * 1024ull * 1024ull;
};

struct BakedTextureSet {
    std::shared_ptr<const scene::TexturePayload> baseColor;
    std::shared_ptr<const scene::TexturePayload> normal;
    std::shared_ptr<const scene::TexturePayload> metallicRoughnessAo;
};

struct RegisteredTextureIndices {
    scene::TextureIndex baseColorTex = scene::kNoTexture;
    scene::TextureIndex normalTex = scene::kNoTexture;
    scene::TextureIndex ormTex = scene::kNoTexture;
};

// Dimensions are bounded to 2048 per axis. Invalid parameters or non-finite
// evaluator samples throw std::invalid_argument. With a task graph the evaluator
// must permit concurrent calls; borrowed state must remain immutable and alive
// until this call returns, even when it throws.
// Repeat wrapping only produces a seamless tile if the evaluator is periodic.
// The estimate validates parameters and conservatively includes simultaneous
// current/next floating mip states and the complete packed output. Exceeding
// maxWorkingBytes throws GenerationAdmissionError(ScratchBudget), before calling
// the evaluator or submitting work. It is a storage envelope, not measured RSS.
[[nodiscard]] std::uint64_t estimateTextureBakeWorkingBytes(const TextureBakeParams& params);

struct PatternTextureBakeRequest {
    SurfaceFieldEvaluator evaluator;
    TextureBakeParams params{};
};

[[nodiscard]] BakedTextureSet bakeProceduralTextureSet(
    const SurfaceFieldEvaluator& evaluator,
    const TextureBakeParams& params,
    core::TaskGraph* optionalTaskGraph = nullptr);

// Concurrent multi-material batch baker. Evaluates mip-0 heightfields, extracts
// gradients/normals, downsamples Toksvig mips, and runs block encoding across all
// requests with zero nested TaskGraph submissions and 100% bit-exact parity
// with sequential bakeProceduralTextureSet().
[[nodiscard]] std::vector<BakedTextureSet> bakePatternTextureSetBatch(
    std::span<const PatternTextureBakeRequest> requests,
    core::TaskGraph* optionalTaskGraph = nullptr);

[[nodiscard]] RegisteredTextureIndices registerBakedTextures(
    SceneCompiler& compiler,
    const std::string& uriPrefix,
    const BakedTextureSet& baked,
    bool seamlessWrap = true);

// ─── Curated Procedural Surface Evaluators ───────────────────────────────────

// Warm Hinoki/cedar or dark charred Sugi-ban timber grain with optional inlaid
// glowing `PatternGraph` (circuit traces, mycelium veins, or botanical murals).
[[nodiscard]] SurfaceFieldEvaluator makeTimberWithInlayEvaluator(
    const math::vec3& woodLightLinear,
    const math::vec3& woodDarkLinear,
    const math::vec3& inlayTintLinear,
    const SeedTree& seed,
    const math2B::PatternGraph* optionalInlayGraph = nullptr,
    math::vec2 graphDomainMin = {-1.0f, -1.0f},
    math::vec2 graphDomainMax = { 1.0f,  1.0f},
    float baseRoughness = 0.58f);

// Weathered temple basalt/granite stone with optional Gray-Scott reaction-diffusion
// lichen/coral patina and optional bioluminescent/circuit `PatternGraph` fissures.
[[nodiscard]] SurfaceFieldEvaluator makeStonePatinaEvaluator(
    const math::vec3& stoneBaseLinear,
    const math::vec3& patinaTintLinear,
    const SeedTree& seed,
    const patterns::ReactionDiffusionField* optionalRd = nullptr,
    const math2B::PatternGraph* optionalVeinGraph = nullptr,
    math::vec2 graphDomainMin = {-1.0f, -1.0f},
    math::vec2 graphDomainMax = { 1.0f,  1.0f});

// Traditional Japanese *Kumiko* timber fretwork over warm glowing *Washi* paper
// or sci-fi temple energy diffuser screen.
[[nodiscard]] SurfaceFieldEvaluator makeKumikoScreenEvaluator(
    const patterns::CellularPatternField& cellular,
    const math::vec3& frameTimberLinear,
    const math::vec3& paperGlowLinear,
    float paperEmissiveMask = 0.65f,
    math::vec2 domainMin = {-1.0f, -1.0f},
    math::vec2 domainMax = { 1.0f,  1.0f});

// Botanical bark, bamboo culm fiber, or delicate veined petal/leaf surface.
[[nodiscard]] SurfaceFieldEvaluator makeBotanicalSurfaceEvaluator(
    const math::vec3& primaryLinear,
    const math::vec3& secondaryLinear,
    const SeedTree& seed,
    bool isFissuredBark = true,
    float veinEmissiveTipBoost = 0.0f);

} // namespace mgfx::procedural2B::surfaces
