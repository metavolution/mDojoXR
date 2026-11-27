#pragma once

// Continuous 6D Aesthetic Form-Language Space (`FormLanguage`) for `mgfx::procedural2B`.
//
// Rather than hardcoding disjoint rooms, `Procedural 2B` worlds are parameterized
// by a continuous aesthetic vector blending botanical organicism, Zen minimalism,
// sacred retro-futuristic circuitry, meditative luminance, monolithic gravity,
// and weathered natural patina.

#include <algorithm>

#include "mgfx/math/Types.h"

namespace mgfx::procedural2B::worlds {

struct FormLanguageVector {
    float botanicalOrganic  = 0.85f; // [0..1] bonsai, bamboo, lotus, moss, roots, mycelium
    float zenMinimalism     = 0.90f; // [0..1] Kare-sansui sand, Hinoki timber, Kumiko screens, negative space
    float cyberCircuitry    = 0.35f; // [0..1] 45-deg octilinear circuit inlays, LED conduits, holocron rings
    float sacredLuminance   = 0.70f; // [0..1] warm Shaolin/Jedi sanctuary glow vs brooding dark contrast
    float monolithicGravity = 0.30f; // [0..1] towering obsidian/basalt pillars, canted temple buttresses
    float weatheredPatina   = 0.55f; // [0..1] Gray-Scott lichen, moss cushions, aged timber grain

    // Primary palette accents (linear RGB):
    math::vec3 timberPrimary{0.36f, 0.23f, 0.13f};
    math::vec3 timberDark{0.14f, 0.09f, 0.05f};
    math::vec3 stonePrimary{0.24f, 0.25f, 0.27f};
    math::vec3 sandTint{0.68f, 0.66f, 0.62f};
    math::vec3 emissivePrimary{0.22f, 0.92f, 0.78f};   // bioluminescent jade/cyan or Jedi/Sith hue
    math::vec3 emissiveSecondary{1.00f, 0.72f, 0.34f}; // warm paper lantern / incense amber
};

[[nodiscard]] inline FormLanguageVector lerpFormLanguage(
    const FormLanguageVector& a,
    const FormLanguageVector& b,
    float t) noexcept {
    const float u = std::clamp(t, 0.0f, 1.0f);
    FormLanguageVector out{};
    out.botanicalOrganic  = glm::mix(a.botanicalOrganic,  b.botanicalOrganic,  u);
    out.zenMinimalism     = glm::mix(a.zenMinimalism,     b.zenMinimalism,     u);
    out.cyberCircuitry    = glm::mix(a.cyberCircuitry,    b.cyberCircuitry,    u);
    out.sacredLuminance   = glm::mix(a.sacredLuminance,   b.sacredLuminance,   u);
    out.monolithicGravity = glm::mix(a.monolithicGravity, b.monolithicGravity, u);
    out.weatheredPatina   = glm::mix(a.weatheredPatina,   b.weatheredPatina,   u);
    out.timberPrimary     = glm::mix(a.timberPrimary,     b.timberPrimary,     u);
    out.timberDark        = glm::mix(a.timberDark,        b.timberDark,        u);
    out.stonePrimary      = glm::mix(a.stonePrimary,      b.stonePrimary,      u);
    out.sandTint          = glm::mix(a.sandTint,          b.sandTint,          u);
    out.emissivePrimary   = glm::mix(a.emissivePrimary,   b.emissivePrimary,   u);
    out.emissiveSecondary = glm::mix(a.emissiveSecondary, b.emissiveSecondary, u);
    return out;
}

namespace presets {

[[nodiscard]] inline FormLanguageVector zenBotanicalDojo() noexcept {
    return FormLanguageVector{};
}

[[nodiscard]] inline FormLanguageVector jediShaolinSanctum() noexcept {
    FormLanguageVector f{};
    f.botanicalOrganic  = 0.65f;
    f.zenMinimalism     = 0.80f;
    f.cyberCircuitry    = 0.65f;
    f.sacredLuminance   = 0.92f;
    f.monolithicGravity = 0.55f;
    f.weatheredPatina   = 0.40f;
    f.timberPrimary     = {0.46f, 0.34f, 0.21f};
    f.stonePrimary      = {0.42f, 0.40f, 0.36f};
    f.emissivePrimary   = {0.32f, 0.82f, 1.00f};
    f.emissiveSecondary = {1.00f, 0.84f, 0.48f};
    return f;
}

[[nodiscard]] inline FormLanguageVector sithObsidianTemple() noexcept {
    FormLanguageVector f{};
    f.botanicalOrganic  = 0.25f;
    f.zenMinimalism     = 0.45f;
    f.cyberCircuitry    = 0.88f;
    f.sacredLuminance   = 0.22f;
    f.monolithicGravity = 0.96f;
    f.weatheredPatina   = 0.30f;
    f.timberPrimary     = {0.08f, 0.08f, 0.10f};
    f.timberDark        = {0.03f, 0.03f, 0.04f};
    f.stonePrimary      = {0.07f, 0.07f, 0.09f};
    f.sandTint          = {0.14f, 0.13f, 0.15f};
    f.emissivePrimary   = {1.00f, 0.14f, 0.10f};
    f.emissiveSecondary = {1.00f, 0.42f, 0.08f};
    return f;
}

[[nodiscard]] inline FormLanguageVector retroSpaceshipHangar() noexcept {
    FormLanguageVector f{};
    f.botanicalOrganic  = 0.45f;
    f.zenMinimalism     = 0.65f;
    f.cyberCircuitry    = 0.92f;
    f.sacredLuminance   = 0.62f;
    f.monolithicGravity = 0.72f;
    f.weatheredPatina   = 0.25f;
    f.timberPrimary     = {0.26f, 0.28f, 0.32f};
    f.timberDark        = {0.10f, 0.12f, 0.15f};
    f.stonePrimary      = {0.18f, 0.20f, 0.24f};
    f.emissivePrimary   = {0.20f, 0.90f, 0.88f};
    f.emissiveSecondary = {0.98f, 0.64f, 0.24f};
    return f;
}

[[nodiscard]] inline FormLanguageVector forestLichtung() noexcept {
    FormLanguageVector f{};
    f.botanicalOrganic  = 1.00f;
    f.zenMinimalism     = 0.55f;
    f.cyberCircuitry    = 0.15f;
    f.sacredLuminance   = 0.78f;
    f.monolithicGravity = 0.25f;
    f.weatheredPatina   = 0.90f;
    f.timberPrimary     = {0.26f, 0.17f, 0.10f};
    f.stonePrimary      = {0.22f, 0.25f, 0.22f};
    f.emissivePrimary   = {0.28f, 0.96f, 0.68f};
    f.emissiveSecondary = {0.72f, 0.58f, 1.00f};
    return f;
}

/// Contemplative Sanctuary (Room04b1 successor): generous architectural silence (Ma),
/// warm Hinoki timber, weathered Kyoto basalt, pale raked gravel, and subtle lantern amber.
[[nodiscard]] inline FormLanguageVector contemplativeSanctuary() noexcept {
    FormLanguageVector f{};
    f.botanicalOrganic  = 0.78f;
    f.zenMinimalism     = 0.96f;
    f.cyberCircuitry    = 0.08f;
    f.sacredLuminance   = 0.84f;
    f.monolithicGravity = 0.34f;
    f.weatheredPatina   = 0.62f;
    f.timberPrimary     = {0.46f, 0.32f, 0.20f};
    f.timberDark        = {0.16f, 0.11f, 0.07f};
    f.stonePrimary      = {0.23f, 0.25f, 0.27f};
    f.sandTint          = {0.82f, 0.79f, 0.73f};
    f.emissivePrimary   = {0.88f, 0.76f, 0.52f};
    f.emissiveSecondary = {0.98f, 0.74f, 0.40f};
    return f;
}

/// Room04b2: quiet mineral walls and cool river accents around the same open court.
[[nodiscard]] inline FormLanguageVector mineralRiverSanctuary() noexcept {
    FormLanguageVector f = contemplativeSanctuary();
    f.botanicalOrganic = 0.58f;
    f.monolithicGravity = 0.55f;
    f.weatheredPatina = 0.76f;
    f.timberPrimary = {0.31f, 0.30f, 0.27f};
    f.timberDark = {0.12f, 0.15f, 0.15f};
    f.stonePrimary = {0.30f, 0.35f, 0.34f};
    f.sandTint = {0.72f, 0.74f, 0.68f};
    f.emissivePrimary = {0.28f, 0.62f, 0.59f};
    f.emissiveSecondary = {0.72f, 0.67f, 0.49f};
    return f;
}

} // namespace presets

} // namespace mgfx::procedural2B::worlds
