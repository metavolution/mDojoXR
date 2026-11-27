#pragma once
#include "mgfx/procedural2A/Types.h"
namespace mgfx::proc2a {
Mesh box(vec3 size);
Mesh stone(Id seed,vec3 size,Quality,WorkBudget&);
Mesh leaf(float length, float width, std::uint32_t segments=4);
Mesh sweep(std::span<const vec3> points, std::span<const float> radii, std::uint32_t sides, WorkBudget&);
Mesh graphMesh(const PatternGraph&, Representation, std::uint32_t sides, WorkBudget&);
void append(Mesh& target, const Mesh& source, const mat4& transform=mat4(1));
void finish(Mesh&);
void validate(const Mesh&);
struct Plant { Mesh stem, leaves, flowers; };
// Append species to preserve existing recipe/species identities.
enum class PlantKind { Bonsai, Bamboo, Fern, Lotus, PineBonsai, BroadleafBonsai, LeafyBush, FlowerCluster };
Plant plant(PlantKind, Id seed, Quality, WorkBudget&);
void composeForest(GeneratedWorld&, WorkBudget&);
Mesh starfield(Id seed, std::uint32_t count, WorkBudget&);
} // namespace mgfx::proc2a
