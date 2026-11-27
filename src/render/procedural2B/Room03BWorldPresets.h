#pragma once

#include <algorithm>
#include <array>
#include <string_view>

#include "mgfx/procedural2B/worlds/FormLanguage.h"
#include "render/procedural2B/Room03BRecipe.h"

namespace mdojo::procedural2B {

// Product variant policy. Synthesis stays separate from the name/form/hull map.
struct Room03BWorldPreset {
    using FormFactory = mgfx::procedural2B::worlds::FormLanguageVector (*)() noexcept;

    Room03BWorldKind kind;
    FormFactory form;
    FormFactory darkSideForm; // Optional interpolation endpoint for BioCyber.
    bool enclosedSanctuaryHull;
};

inline constexpr std::array<Room03BWorldPreset, 6> kRoom03BWorldPresets{{
    {Room03BWorldKind::ZenBotanicalDojo,
     mgfx::procedural2B::worlds::presets::zenBotanicalDojo, nullptr, true},
    {Room03BWorldKind::JediCyberTemple,
     mgfx::procedural2B::worlds::presets::jediShaolinSanctum, nullptr, true},
    {Room03BWorldKind::SithCyberTemple,
     mgfx::procedural2B::worlds::presets::sithObsidianTemple, nullptr, true},
    {Room03BWorldKind::BioCyberBlend,
     mgfx::procedural2B::worlds::presets::jediShaolinSanctum,
     mgfx::procedural2B::worlds::presets::sithObsidianTemple, true},
    {Room03BWorldKind::RetroHangar,
     mgfx::procedural2B::worlds::presets::retroSpaceshipHangar, nullptr, false},
    {Room03BWorldKind::ForestLichtung,
     mgfx::procedural2B::worlds::presets::forestLichtung, nullptr, false},
}};

[[nodiscard]] constexpr const Room03BWorldPreset& room03BWorldPreset(
    Room03BWorldKind kind) noexcept {
    for (const auto& preset : kRoom03BWorldPresets) {
        if (preset.kind == kind) return preset;
    }
    return kRoom03BWorldPresets.front();
}

[[nodiscard]] constexpr std::string_view room03BWorldVariantName(
    Room03BWorldKind kind) noexcept {
    for (const auto& variant : room03b::kVariantDescriptors) {
        if (variant.kind == kind) return variant.name;
    }
    return room03b::kVariants.front();
}

[[nodiscard]] inline mgfx::procedural2B::worlds::FormLanguageVector
resolveRoom03BFormLanguage(const Room03BParsedRecipe& parsed) noexcept {
    const auto& preset = room03BWorldPreset(parsed.worldKind);
    auto form = preset.form();
    if (preset.darkSideForm != nullptr) {
        form = mgfx::procedural2B::worlds::lerpFormLanguage(
            form, preset.darkSideForm(), parsed.darkSideAlignment);
    }
    if (parsed.circuitOverride.has_value()) {
        form.cyberCircuitry = std::clamp(*parsed.circuitOverride, 0.0f, 1.0f);
    }
    if (parsed.botanyOverride.has_value()) {
        form.botanicalOrganic = std::clamp(*parsed.botanyOverride, 0.0f, 1.0f);
    }
    return form;
}

} // namespace mdojo::procedural2B
