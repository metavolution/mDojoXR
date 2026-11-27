#pragma once

// Small material palette for dynamic/gameplay dojo primitives.
//
// Static environment materials belong to their CPU Scenes and are published
// transactionally through Engine::adopt(); this palette intentionally contains
// only direct primitive cues whose geometry/state is submitted per frame.

#include "mgfx/Engine.h"
#include "render/BoltEnergyFeedback.h"
#include "render/MeleeDroneGlow.h"

namespace mdojo {

struct DojoMaterialPalette {
    mgfx::MaterialHandle fallbackHandle;
    mgfx::MaterialHandle offHandMarker;
    mgfx::MaterialHandle blade;
    mgfx::MaterialHandle bladeAura = mgfx::kInvalidMaterial; // omitted by the local ribbon/cap route
    mgfx::MaterialHandle bladeTrail = mgfx::kInvalidMaterial;
    mgfx::MaterialHandle target;
    mgfx::MaterialHandle targetHit;
    mgfx::MaterialHandle drone;
    std::array<mgfx::MaterialHandle, kMeleeDroneGlowCount> meleeDroneGlow{};
    mgfx::MaterialHandle bolt;
    std::array<mgfx::MaterialHandle, kBoltEnergyMaterialCount> returnedBolts{};
};

// The actual unlit emission changes with the band. Instance base-color tint
// alone cannot attenuate material emission in the existing mesh shader.
inline mgfx::pbr::Material returnedBoltEnergyMaterial(BoltEnergyBand band) {
    const auto& style = boltEnergyStyle(band);
    const mgfx::math::vec3 color(style.color[0], style.color[1], style.color[2]);
    mgfx::pbr::Material material{};
    material.baseColorFactor = mgfx::math::vec4(color, 1.0f);
    material.emissiveFactor = color;
    material.emissiveStrength = style.emission;
    material.roughness = 0.28f;
    material.unlit = true;
    return material;
}

inline DojoMaterialPalette createDojoMaterialPalette(
    mgfx::Engine& engine, bool saberTrailEnabled = false,
    MeleeGlowSignalPolicy meleeSignal = {}, bool bladeAuraEnabled = true) {
    using namespace mgfx;

    DojoMaterialPalette out{};

    pbr::Material cubeMtl{};
    cubeMtl.baseColorFactor = math::vec4(0.80f, 0.30f, 0.15f, 1.0f);
    cubeMtl.metallic        = 0.1f;
    cubeMtl.roughness       = 0.5f;
    out.fallbackHandle = engine.materials()->createMaterial(cubeMtl);

    // Left-controller proxy: a small unlit cyan cue, intentionally distinct
    // from the warm saber handle and combat targets. It is tracking feedback,
    // not an in-world gameplay object.
    pbr::Material handMarkerMtl{};
    handMarkerMtl.baseColorFactor  = math::vec4(0.12f, 0.75f, 1.0f, 1.0f);
    handMarkerMtl.unlit            = true;
    handMarkerMtl.emissiveFactor   = math::vec3(0.08f, 0.55f, 0.9f);
    handMarkerMtl.emissiveStrength = 1.5f;
    out.offHandMarker = engine.materials()->createMaterial(handMarkerMtl);

    // Hot, cool-white core. Unlit emission stays bright regardless of room
    // shadows; the existing HDR bloom pass spreads its light beyond geometry.
    pbr::Material bladeMtl{};
    bladeMtl.baseColorFactor  = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
    bladeMtl.roughness        = 0.3f;
    bladeMtl.unlit            = true;
    bladeMtl.emissiveFactor   = math::vec3(0.9f, 0.95f, 1.0f);
    bladeMtl.emissiveStrength = 6.0f;
    out.blade = engine.materials()->createMaterial(bladeMtl);

    // Canonical blade aura: one bounded translucent envelope around the exact
    // emitter->tip gameplay segment. The bundled GLB's authored blade layers
    // are stripped before adoption, so this is the sole soft-glow geometry and
    // can never disagree with collision reach.
    pbr::Material bladeAuraMtl{};
    bladeAuraMtl.baseColorFactor  = math::vec4(0.04f, 0.32f, 1.0f, 0.24f);
    bladeAuraMtl.emissiveFactor   = math::vec3(0.02f, 0.28f, 1.0f);
    bladeAuraMtl.emissiveStrength = 7.0f;
    bladeAuraMtl.alphaMode        = pbr::AlphaMode::Blend;
    bladeAuraMtl.unlit            = true;
    // Only the outer face: blending the rear surface again thickens the halo.
    bladeAuraMtl.doubleSided      = false;
    // The local ribbon/cap route never submits the cylindrical aura. Do not
    // allocate an unused material; callers without that route keep the default.
    if (bladeAuraEnabled) {
        out.bladeAura = engine.materials()->createMaterial(bladeAuraMtl);
    }

    // Motion persistence has its own low-energy material. Reusing the hot
    // opaque blade makes even dim tints read as solid white duplicate blades.
    pbr::Material trailMtl{};
    trailMtl.baseColorFactor  = math::vec4(0.04f, 0.35f, 0.85f, 1.0f);
    trailMtl.emissiveFactor   = math::vec3(0.02f, 0.28f, 0.70f);
    trailMtl.emissiveStrength = 0.6f;
    trailMtl.alphaMode        = pbr::AlphaMode::Blend;
    trailMtl.unlit            = true;
    trailMtl.doubleSided      = false;
    if (saberTrailEnabled) {
        out.bladeTrail = engine.materials()->createMaterial(trailMtl);
    }

    pbr::Material targetMtl{};
    targetMtl.baseColorFactor  = math::vec4(0.85f, 0.15f, 0.10f, 1.0f);
    targetMtl.metallic         = 0.35f;
    targetMtl.roughness        = 0.32f;
    targetMtl.emissiveFactor   = math::vec3(0.6f, 0.08f, 0.05f);
    targetMtl.emissiveStrength = 1.5f;
    out.target = engine.materials()->createMaterial(targetMtl);

    pbr::Material targetHitMtl{};
    targetHitMtl.baseColorFactor  = math::vec4(1.0f, 0.75f, 0.20f, 1.0f);
    targetHitMtl.metallic         = 0.45f;
    targetHitMtl.roughness        = 0.25f;
    targetHitMtl.emissiveFactor   = math::vec3(1.0f, 0.65f, 0.15f);
    targetHitMtl.emissiveStrength = 8.0f;
    out.targetHit = engine.materials()->createMaterial(targetHitMtl);

    // Training drone: brushed anodized gunmetal shell with a focused crimson core glow.
    pbr::Material droneMtl{};
    droneMtl.baseColorFactor  = math::vec4(0.26f, 0.28f, 0.33f, 1.0f);
    droneMtl.metallic         = 0.85f;
    droneMtl.roughness        = 0.28f;
    droneMtl.emissiveFactor   = math::vec3(0.8f, 0.10f, 0.05f);
    droneMtl.emissiveStrength = 1.35f;
    out.drone = engine.materials()->createMaterial(droneMtl);

    // One generation-owned emissive material per melee state. Tint alone only
    // changes base color in mesh.frag, not material emission; the old shared
    // reddish drone material could not produce a genuinely purple/cyan bloom.
    // No per-frame material writes, new shader family, halo mesh or knife mesh.
    const float meleeEmissionScale = meleeGlowEmissionScale(meleeSignal);
    for (std::size_t i = 0; i < out.meleeDroneGlow.size(); ++i) {
        const MeleeDroneGlowStyle& style = kMeleeDroneGlowStyles[i];
        pbr::Material glowMtl{};
        glowMtl.unlit = true;
        glowMtl.baseColorFactor = math::vec4(
            style.baseColor[0], style.baseColor[1], style.baseColor[2], 1.0f);
        glowMtl.emissiveFactor = math::vec3(
            style.emissiveColor[0], style.emissiveColor[1], style.emissiveColor[2]);
        glowMtl.emissiveStrength = style.emissionStrength * meleeEmissionScale;
        out.meleeDroneGlow[i] = engine.materials()->createMaterial(glowMtl);
    }

    // Blaster bolt: hot red tracer. Emissive is deliberately kept in a range
    // where the *red channel* saturates but green/blue stay low, so the core
    // reads saturated red rather than clipping to white. At strength 10 the
    // effective emissive was (10, 1.5, 0.8) — well past the display range on
    // all three channels, so exposure+tonemap drove the core to white (the
    // drone, at strength 1.2, stayed in-gamut and read red). Strength 3 gives
    // (3.0, 0.45, 0.24): red still blooms hot, green/blue stay sub-unity, so
    // the tracer tonemaps to red-with-a-bright-core instead of white.
    pbr::Material boltMtl{};
    boltMtl.baseColorFactor  = math::vec4(1.0f, 0.25f, 0.15f, 1.0f);
    boltMtl.roughness        = 0.3f;
    boltMtl.emissiveFactor   = math::vec3(1.0f, 0.15f, 0.08f);
    boltMtl.emissiveStrength = 3.0f;
    out.bolt = engine.materials()->createMaterial(boltMtl);

    // Fixed generation-owned palette: no material mutation or creation in draw.
    for (std::size_t i = 0; i < out.returnedBolts.size(); ++i) {
        out.returnedBolts[i] = engine.materials()->createMaterial(
            returnedBoltEnergyMaterial(static_cast<BoltEnergyBand>(i)));
    }

    return out;
}

}  // namespace mdojo
