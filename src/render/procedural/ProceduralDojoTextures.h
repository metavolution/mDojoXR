#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TexturePayload.h"
#include "render/procedural/ProceduralDojoConfig.h"

namespace mdojo::procedural {

struct ProceduralDojoTextureSet {
    mgfx::scene::TextureIndex structuralNormal      = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex structuralMrao        = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex structuralAnisotropy  = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex panelNormal           = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex panelMrao             = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex floorDeckNormal       = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex floorDeckMrao         = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex zenSandNormal         = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex zenSandMrao           = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex spaceBackdropEmissive = mgfx::scene::kNoTexture;
};

// Geometry decides demand; texture synthesis owns payloads and scene-local
// indices. Disabled or empty sub-parts must not reserve texture resources.
struct ProceduralDojoTextureDemand {
    bool structural = false;
    bool panels = false;
    bool floorDeck = false;
    bool zenSand = false;
    bool spaceBackdrop = false;
};

struct ProceduralDecorationTextureSet {
    mgfx::scene::TextureIndex crystalNormal               = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex crystalMrao                 = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex crystalIridescenceThickness = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex foliageNormal               = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex foliageMrao                 = mgfx::scene::kNoTexture;
};

struct ProceduralDecorationTextureDemand {
    bool crystals = false;
    bool foliage = false;
};

// Generates or retrieves cached deterministic procedural normal and MRAO textures
// for the architectural sub-parts and attaches them to `scene.textures`.
ProceduralDojoTextureSet attachProceduralDojoTextures(
    mgfx::scene::Scene& scene,
    const ProceduralDojoConfig& config,
    const ProceduralDojoTextureDemand& demand);

// Generates or retrieves cached deterministic procedural normal and MRAO textures
// for demanded crystal/foliage groups and attaches them to `scene.textures`.
ProceduralDecorationTextureSet attachProceduralDecorationTextures(
    mgfx::scene::Scene& scene,
    std::uint32_t resolution,
    std::uint64_t seed,
    const ProceduralDecorationTextureDemand& demand);

// Lower-level seeded synthesis functions:
[[nodiscard]] mgfx::scene::TextureSource makeSciFiStructuralNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 100u);

[[nodiscard]] mgfx::scene::TextureSource makeSciFiStructuralMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 101u);

[[nodiscard]] mgfx::scene::TextureSource makeSciFiPanelNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 102u);

[[nodiscard]] mgfx::scene::TextureSource makeSciFiPanelMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 103u);

[[nodiscard]] mgfx::scene::TextureSource makeSciFiDeckNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 104u);

[[nodiscard]] mgfx::scene::TextureSource makeSciFiDeckMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 105u);

[[nodiscard]] mgfx::scene::TextureSource makeSpaceBackdropEmissiveTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 106u);

[[nodiscard]] mgfx::scene::TextureSource makeSciFiStructuralAnisotropyTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 107u);

[[nodiscard]] mgfx::scene::TextureSource makeZenRakedSandNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 108u);

[[nodiscard]] mgfx::scene::TextureSource makeZenRakedSandMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 109u);

[[nodiscard]] mgfx::scene::TextureSource makeCrystalFacetNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 201u);

[[nodiscard]] mgfx::scene::TextureSource makeCrystalFacetMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 202u);

[[nodiscard]] mgfx::scene::TextureSource makeCrystalIridescenceThicknessTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 205u);

[[nodiscard]] mgfx::scene::TextureSource makeBotanyFoliageNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 203u);

[[nodiscard]] mgfx::scene::TextureSource makeBotanyFoliageMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag = 204u);

}  // namespace mdojo::procedural
