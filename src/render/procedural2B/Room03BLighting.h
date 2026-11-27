#pragma once

#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"

namespace mdojo::procedural2B::detail {

[[nodiscard]] mgfx::procedural2B::surfaces::SculpturalLightRig buildBaseSanctuaryLightRig(
    const mgfx::procedural2B::worlds::FormLanguageVector& form,
    float floorY) noexcept;

} // namespace mdojo::procedural2B::detail
