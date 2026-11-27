#pragma once
//
// mgfx/pbr/MaterialPresets.h — named, intent-rich pbr::Material factories
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what this header *is*
// ─────────────────────────────────────────────────────────────────────────────
//
// Authoring a `pbr::Material` value-by-value at every call site turns scenes
// into walls of magic numbers ("0.95, 0.93, 0.88, metallic 1.0, roughness
// 0.05 — what is this?"). Every preset in this header packages a single
// canonical surface — chrome, frosted glass, velvet, soap bubble — into a
// one-line factory that reads as intent, not arithmetic:
//
//     auto m = engine.createMaterial(pbr::preset::frostedGlass());
//
// Each preset:
//   * sets only the fields that *intentionally* diverge from the
//     `Material{}` identity defaults (P1 — sentinel discipline). Reading the
//     preset body therefore answers "what makes this surface that surface?"
//     by inspection, not by diff-against-identity.
//   * exercises a distinct lobe of the BRDF (or a distinct KHR extension)
//     so the library doubles as a visual-test corpus for the renderer:
//     each preset is a "canary" for one shading path.
//   * is provenance-commented one line above the body — F0 values for
//     metals come from the Filament/Frostbite tables; thin-film thickness
//     ranges come from the KHR_iridescence reference implementation.
//
// Adding a preset is a pure additive header diff — no CMake change, no
// shader change, no descriptor change.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   Filament documentation §4.8 (PBR conversion tables; metal F0)
//   "Real Shading in Unreal Engine 4", Karis 2013 (clearcoat car paint)
//   KHR_materials_iridescence reference (thin-film thickness 100..400 nm
//                                          covers visible-spectrum interference)
//   KHR_materials_transmission + KHR_materials_volume specs
//
#include "Material.h"
#include "../math/Types.h"

namespace mgfx::pbr::preset {

// ─── Canonical anchor: matte white dielectric ─────────────────────────────
// `Material{}` already produces a fully-rough white dielectric; this alias
// is here for code that wants a *named* anchor in tests/diffs ("this draw
// uses the identity surface — anything else is the test signal").
inline Material mattePaint() noexcept {
    return Material{};  // bare identity — by construction the BRDF baseline
}

// ─── Plastic red — calibration dielectric ─────────────────────────────────
// Mid-roughness opaque dielectric. The vanilla "is the renderer alive?"
// test surface — no extension lobes, no transmission, no metalness.
inline Material plasticRed() noexcept {
    Material m{};
    m.baseColorFactor = math::vec4(0.85f, 0.07f, 0.07f, 1.0f);
    m.roughness        = 0.45f;
    return m;
}

// ─── Chrome — clean dielectric metal ──────────────────────────────────────
// F0 ≈ (0.95, 0.93, 0.88) is the canonical Filament/Frostbite chrome value.
// Roughness 0.05 reads as a polished mirror without going fully singular at
// 0.0 (which the GGX kernel handles, but produces less natural contact
// highlights than a hair of micro-roughness).
inline Material chrome() noexcept {
    Material m{};
    m.baseColorFactor = math::vec4(0.95f, 0.93f, 0.88f, 1.0f);
    m.metallic         = 1.0f;
    m.roughness        = 0.05f;
    return m;
}

// ─── Brushed gold — anisotropic metal (KHR_anisotropy showcase) ──────────
// Gold F0 ≈ (1.000, 0.766, 0.336). `anisotropyStrength = 0.85` produces the
// streaked highlight reading of brushed/grooved metal; `rotation = 0` means
// the streaks run along the tangent (U) axis — surfaces that want the
// streaks running along V should set rotation = π/2 at the call site.
inline Material brushedGold() noexcept {
    Material m{};
    m.baseColorFactor    = math::vec4(1.000f, 0.766f, 0.336f, 1.0f);
    m.metallic            = 1.0f;
    m.roughness           = 0.35f;
    m.anisotropyStrength = 0.85f;
    return m;
}

// ─── Frosted glass — KHR_transmission + KHR_volume showcase ──────────────
// Roughness 0.25 reads as etched/sandblasted, not mirror; high transmission
// + a finite thickness + a slight cool tint at the attenuation distance
// reads as a sheet of architectural privacy glass. IOR 1.52 is canonical
// soda-lime glass. Exercises the just-landed binding 6 (transmission) +
// binding 9 (thickness) descriptor surface.
inline Material frostedGlass() noexcept {
    Material m{};
    m.baseColorFactor      = math::vec4(0.95f, 0.97f, 1.00f, 1.0f);
    m.roughness             = 0.25f;
    m.alphaMode             = AlphaMode::Blend;
    m.ior                   = 1.52f;
    m.transmissionFactor    = 0.85f;
    m.thicknessFactor       = 0.50f;
    m.attenuationDistance   = 1.5f;
    m.attenuationColor      = math::vec3(0.92f, 0.96f, 1.00f);
    return m;
}

// ─── Clear-coated car paint — KHR_clearcoat showcase ─────────────────────
// A pigmented dielectric base under a thin, smooth clearcoat. The base is
// roughened so the diffuse colour reads through; the clearcoat layer adds
// a near-mirror highlight on top. Karis's UE4 paint reference: clearcoat
// roughness 0.05–0.10 is "factory finish", >0.20 is "weathered".
inline Material clearCoatCarPaint() noexcept {
    Material m{};
    m.baseColorFactor          = math::vec4(0.05f, 0.10f, 0.45f, 1.0f);
    m.roughness                 = 0.55f;
    m.clearcoatFactor           = 1.0f;
    m.clearcoatRoughnessFactor = 0.05f;
    return m;
}

// ─── Velvet — KHR_sheen showcase ─────────────────────────────────────────
// Cloth-style retroreflective rim from microfibre back-scatter. Sheen colour
// near-white with a hint of warmth is the canonical "deep red velvet"
// reading — the diffuse base carries the colour, the sheen carries the
// silhouette glint. Sheen roughness controls the rim width.
inline Material velvet() noexcept {
    Material m{};
    m.baseColorFactor       = math::vec4(0.40f, 0.05f, 0.10f, 1.0f);
    m.roughness              = 0.85f;
    m.sheenColorFactor      = math::vec3(0.95f, 0.85f, 0.85f);
    m.sheenRoughnessFactor  = 0.40f;
    return m;
}

// ─── Soap bubble — KHR_iridescence + KHR_transmission combo showcase ─────
// Thin-film interference over a near-mirror transmissive surface. The
// thickness range 100..400 nm covers the visible-spectrum interference
// orders that produce the swirling rainbow (KHR_iridescence reference
// uses the same band). Bubbles refract weakly — IOR ≈ 1.33 (water).
inline Material soapBubble() noexcept {
    Material m{};
    m.baseColorFactor          = math::vec4(0.95f, 0.97f, 1.00f, 1.0f);
    m.roughness                 = 0.05f;
    m.alphaMode                 = AlphaMode::Blend;
    m.ior                       = 1.33f;
    m.transmissionFactor        = 0.95f;
    m.thicknessFactor           = 0.001f;
    m.iridescenceFactor         = 1.0f;
    m.iridescenceIor            = 1.30f;
    m.iridescenceThicknessMin  = 100.0f;
    m.iridescenceThicknessMax  = 400.0f;
    return m;
}

// ─── Emissive panel — KHR_emissive_strength showcase ─────────────────────
// Black diffuse base so the surface reads as "pure light source". `strength`
// is a linear multiplier on `emissiveFactor`; >1 is the canonical use of
// KHR_emissive_strength (HDR-bloomable light panels). Default 4× is
// roughly the threshold where a 1 m² panel reads as a practical light
// in a calmly-exposed scene.
inline Material emissivePanel(math::vec3 color,
                                float      strength = 4.0f) noexcept {
    Material m{};
    m.baseColorFactor   = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    m.emissiveFactor    = color;
    m.emissiveStrength  = strength;
    return m;
}

// ─── Unlit flat — KHR_materials_unlit showcase ───────────────────────────
// Skips the BRDF entirely — the surface is `baseColorFactor` regardless of
// lighting. The right primitive for UI overlays, debug visualisations, sky
// domes that don't sample the atmosphere, and stylised non-photo-real
// rendering modes. Set `alphaMode` at the call site for translucency.
inline Material unlitFlat(math::vec3 color, float alpha = 1.0f) noexcept {
    Material m{};
    m.baseColorFactor = math::vec4(color, alpha);
    m.unlit            = true;
    return m;
}

// ─────────────────────────────────────────────────────────────────────────────
// TRANSITION / WEATHERED SURFACE PRESETS
// ─────────────────────────────────────────────────────────────────────────────
//
// The five presets below are designed as *natural endpoints for MaterialMorph*
// transitions. Each pairs with an existing "clean" preset:
//
//   chrome()           → tarnishedSilver()   (aging / corrosion)
//   chrome()           → heatedMetal()        (forge heat / quench)
//   brushedGold()      → rustedIron()         (corrosion — different F0 family)
//   velvet()           → wornLeather()        (fabric → aged leather)
//   mattePaint()       → wetAsphalt()         (dry → wet surface)
//
// Together they exercise the full KHR extension surface in morph context:
//   wetAsphalt    → KHR_materials_clearcoat (water film layer)
//   rustedIron    → degraded metallic (partial oxide surface)
//   wornLeather   → KHR_materials_sheen (worn microfibre)
//   tarnishedSilver → metallic F0 reduction + roughness increase
//   heatedMetal   → metallic + KHR_materials_emissive_strength
// ─────────────────────────────────────────────────────────────────────────────

// ─── Wet asphalt — clearcoat water-film over rough dielectric ─────────────
// The clearcoat lobe (KHR_materials_clearcoat) approximates the thin water
// film on road surfaces. The base is left rough (aggregate texture visible
// through the water); the coat is near-smooth (water at the micro-scale is
// essentially a mirror). Wet asphalt is distinctively dark — water fills the
// surface voids and suppresses retroreflection, dropping apparent albedo
// to ~0.04 (measured from road surface surveys). clearcoatFactor = 0.95
// so the wet highlight is dominant but a hair of base diffuse still reads.
inline Material wetAsphalt() noexcept {
    Material m{};
    m.baseColorFactor          = math::vec4(0.04f, 0.04f, 0.05f, 1.0f);
    m.roughness                 = 0.70f;
    m.clearcoatFactor           = 0.95f;
    m.clearcoatRoughnessFactor = 0.01f;
    return m;
}

// ─── Rusted iron — degraded metallic (KHR corrosion analogue) ────────────
// Iron oxide (rust) is structurally a non-metal: it breaks the continuous
// metallic surface into a mix of conductive iron and dielectric oxide.
// metallic = 0.5 models the transition zone. The orange-brown baseColor
// is the characteristic colour of Fe₂O₃ (haematite). roughness = 0.88
// matches the coarse, pitted texture of advanced corrosion. No KHR
// extensions are needed — the base BRDF already produces the right look
// once the metallic/colour/roughness values are dialled in.
// Pairs with chrome() or brushedGold() for corrosion morph transitions.
inline Material rustedIron() noexcept {
    Material m{};
    m.baseColorFactor = math::vec4(0.42f, 0.13f, 0.03f, 1.0f);
    m.metallic         = 0.50f;
    m.roughness        = 0.88f;
    return m;
}

// ─── Worn leather — aged dielectric with residual microfibre sheen ────────
// Natural leather is a rough dielectric; the sheen lobe (KHR_materials_sheen)
// captures the retroreflective glow from exposed, worn surface fibres.
// The base colour is a dark warm brown (heavily worn saddle / book leather).
// Sheen roughness 0.65 produces a wide, diffuse rim characteristic of abraded
// fabric — not the tight silhouette of fresh velvet. Pairs with velvet() for
// fabric-ageing transitions, or with itself at lower roughness for new leather.
inline Material wornLeather() noexcept {
    Material m{};
    m.baseColorFactor      = math::vec4(0.22f, 0.10f, 0.04f, 1.0f);
    m.roughness             = 0.72f;
    m.sheenColorFactor     = math::vec3(0.20f, 0.13f, 0.07f);
    m.sheenRoughnessFactor = 0.65f;
    return m;
}

// ─── Tarnished silver — oxidised chrome (silver sulphide patina) ──────────
// Silver tarnish (Ag₂S) darkens the surface and shifts the F0 warm. The
// original near-mirror chrome (roughness 0.05) becomes a dull, scratched
// surface: roughness 0.60 is the empirical reading of heavily-tarnished
// silverware photographed under collimated light. baseColorFactor retains
// metallic = 1.0 — the underlying material is still metal; only the
// surface state has degraded. Pairs directly with chrome() for polish/age
// morph transitions (animate `t` from 0 → 1 to simulate tarnishing over time).
inline Material tarnishedSilver() noexcept {
    Material m{};
    m.baseColorFactor = math::vec4(0.48f, 0.42f, 0.33f, 1.0f);
    m.metallic         = 1.0f;
    m.roughness        = 0.60f;
    return m;
}

// ─── Heated metal — glowing forge steel (KHR_emissive_strength showcase) ──
// Steel at ~700–850 °C transitions from black heat into dull red / orange
// red heat. emissiveFactor (1.0, 0.22, 0.02) approximates the ~850 °C
// planckian locus; emissiveStrength 3.0 pushes it into the bloom band at
// default scene exposure. The dark metallic base models forge scale — the
// thin oxide layer that forms on hot steel, reducing specular brightness
// vs polished chrome while preserving metallic character. Pairs with
// chrome() for heat/quench transitions, or with tarnishedSilver() for
// post-quench cooling animations.
inline Material heatedMetal() noexcept {
    Material m{};
    m.baseColorFactor  = math::vec4(0.18f, 0.16f, 0.14f, 1.0f);
    m.metallic          = 1.0f;
    m.roughness         = 0.50f;
    m.emissiveFactor   = math::vec3(1.00f, 0.22f, 0.02f);
    m.emissiveStrength = 3.0f;
    return m;
}

}  // namespace mgfx::pbr::preset
