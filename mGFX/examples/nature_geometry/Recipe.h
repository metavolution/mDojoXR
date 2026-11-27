#pragma once

#include "ForestOpusGeometry.h"

#include <cstdint>

// The same explicit recipe feeds the offline exporter and the native example.
// A boulder is useful without requiring a landscape, simulation, or renderer.
namespace nature_example {
struct Recipe {
    std::uint32_t seed = 42;
    int variant = 0;
};

inline epi_sculpt::forest_opus::OpusMesh build(const Recipe& recipe) {
    return epi_sculpt::forest_opus::buildBoulderMesh(recipe.seed, recipe.variant);
}
} // namespace nature_example
