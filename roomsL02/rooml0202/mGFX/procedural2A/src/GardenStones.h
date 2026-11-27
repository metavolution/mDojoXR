#pragma once
#include "mgfx/procedural2A/Geometry.h"
#include <array>
namespace mgfx::proc2a::detail {
struct GardenStoneGroup { std::array<mat4,3> transforms{}; unsigned count=0; };
// Returns bed-local placements, grounded on the existing sand surface.
GardenStoneGroup gardenStones(Id, const Mesh& stone, const Mesh& plantStem,
                             float plantYaw, WorkBudget&);
}
