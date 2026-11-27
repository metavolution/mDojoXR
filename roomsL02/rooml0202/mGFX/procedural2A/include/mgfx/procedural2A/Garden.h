#pragma once
#include "mgfx/procedural2A/Geometry.h"

namespace mgfx::proc2a {
// Product-owned architecture supplies free reservations in metres. A garden
// owns only its raised bed, sand, stone and plant; never a floor or room shell.
// Inherited ornament fields (including pattern and representation) are checked
// for valid ranges but do not request ornament modules for this composition.
// Botany is required, and a Bonsai slot additionally requires branch support.
enum class GardenStoneStyle { Uniform, Varied };
struct GardenSlot {
    Id id=0;
    vec3 root{};
    Box reservation{};
    PlantKind species=PlantKind::Bonsai;
    GardenStoneStyle stoneStyle=GardenStoneStyle::Uniform;
};
std::expected<GeneratedWorld,Error> generateGarden(
    const Recipe&, std::span<const GardenSlot>, const Limits&, const bool* cancelled=nullptr);
} // namespace mgfx::proc2a
