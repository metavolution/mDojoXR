#pragma once
#include "mgfx/procedural2A/Types.h"
namespace mgfx::proc2a {
PatternGraph hexGraph(vec2 extent, float cellRadius, WorkBudget&);
float hexField(vec2 uv, float cells) noexcept;
PatternGraph branching(Id seed, std::uint32_t depth, float height, WorkBudget&);
PatternGraph colonize(Id seed, std::uint32_t attractors, std::uint32_t steps, WorkBudget&);
struct CircuitRequest {
    std::uint32_t width=24,height=24;
    std::uint32_t start=0, goal=575, maxExpansions=10000;
    float spacing=.08f;
    float bendRadius=.02f; // bounded quadratic corner rounds; zero retains lattice
    std::vector<bool> blocked; // width*height cells, already expanded for clearance
};
std::expected<PatternGraph,Error> route(const CircuitRequest&, WorkBudget&);
PatternGraph mycelium(Id seed, std::uint32_t steps, WorkBudget&);
FieldTile cells(Id seed, std::uint32_t edge, std::uint32_t sites, WorkBudget&);
FieldTile reactionDiffusion(Id seed, std::uint32_t edge, std::uint32_t steps, WorkBudget&);
float sandField(vec2 metres, std::span<const vec2> stones, float wavelength);
} // namespace mgfx::proc2a
