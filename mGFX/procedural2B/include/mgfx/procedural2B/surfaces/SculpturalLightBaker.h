#pragma once

// Placement-Aware Sculptural Hemisphere GI, Contact AO & Colored Emissive
// Bounce Baker (`SculpturalLightBaker`) for `mgfx::procedural2B`.
//
// Why this matters (`[GFX-AESTHETIC 6]`):
//   On Quest 3 (`PerformanceTier::Med`), large architectural walls, coffered
//   ceilings, and raked Zen gravel run on the fast `TexturedUnlit` shader
//   pipeline (`baseColor * vertexColor + emissive * tex.a`). By baking smooth
//   hemisphere sky/ground irradiance, wrapped key-light relief, floor/wall
//   contact AO, and colored emissive bounce halos from nearby lanterns/circuits
//   into `scene::Vertex::color`, `Med` tier achieves serene sculptural depth at
//   zero fragment-lighting cost—while `High` tier receives subtle ambient cavity
//   grounding without double-counting direct punctual lights!

#include <functional>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural2B::surfaces {

struct SculpturalEmitter {
    math::vec3 position{0.0f};
    math::vec3 linearColor{1.0f, 0.85f, 0.65f};
    float radius = 3.5f;
    float intensity = 0.45f;
};

struct SculpturalLightRig {
    math::vec3 skyIrradiance{0.78f, 0.84f, 0.95f};
    math::vec3 groundIrradiance{0.34f, 0.31f, 0.28f};

    math::vec3 keyDirection{-0.42f, 0.78f, -0.46f}; // direction *toward* key light
    math::vec3 keyColor{1.05f, 0.98f, 0.90f};
    float keyStrengthOnUnlit = 0.52f;
    float keyStrengthOnPbr = 0.0f; // PBR already evaluates real punctual/directional lights

    float floorY = 0.0f;
    float floorContactAoRange = 0.55f;
    float floorContactAoStrength = 0.28f;

    // Optional spatial AO callback returning [0, 1] multiplier at worldPos:
    std::function<float(const math::vec3&)> customAmbientOcclusion{};

    std::vector<SculpturalEmitter> bounceEmitters{};
};

// Modulates `mesh.vertices[*].color.rgb` in place after transforming vertices
// by `worldTransform` to evaluate world-space irradiance, AO, and emissive bounce.
void bakeSculpturalVertexLighting(
    scene::MeshData& mesh,
    const SculpturalLightRig& rig,
    PerformanceTier tier,
    SemanticMaterialRole materialRole,
    const math::mat4& worldTransform = math::mat4(1.0f));

} // namespace mgfx::procedural2B::surfaces
