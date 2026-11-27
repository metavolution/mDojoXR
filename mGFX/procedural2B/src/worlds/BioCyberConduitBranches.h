#pragma once

#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

namespace mgfx::procedural2B::worlds {

// Adds one bounded, wall-attached botanical graph as a static emissive conduit.
// Open graph ends do not use the closed-loop pulse channel.
void emitBioCyberConduitBranches(SceneCompiler& compiler, const WorldPlan& plan,
                                 scene::MaterialIndex material,
                                 const LivingPhaseChannel& channel);

} // namespace mgfx::procedural2B::worlds
