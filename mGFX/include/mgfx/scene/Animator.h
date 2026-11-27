#pragma once

#include "mgfx/scene/Scene.h"
#include <cstdint>

namespace mgfx::scene {

class Animator {
public:
    // Prepare retained globals, explicitly bound object models and skin palettes,
    // then publish together. Unbound object transforms stay with their owner.
    // Bound models use nodePose.sceneFromPose placement; changing transform
    // directly does not change that placement. Instance-local matrices stay fixed.
    // Overlapping palettes may share identical finite float values. Conflicting
    // writes reject the whole candidate; sharing is re-admitted on every update.
    // rootNodes selects draws, not pose evaluation. Parent/child ownership must
    // form a consistent full forest, including components outside selected draws.
    // Invalid index/time, hierarchy, or unrepresentable pose leaves the scene
    // untouched. Scratch allocation failures may propagate before publication.
    // TRS channels support STEP, LINEAR and glTF CUBICSPLINE. Cubic uses
    // duration-scaled tangents; rotations normalize after component sampling.
    // Invalid/unrepresentable samples leave that channel's incoming TRS
    // untouched. Morph weights are not evaluated by this consumer. Node TRS is
    // authored state, not overwritten by evaluation; only evaluated pose changes.
    [[nodiscard]] static bool tryEvaluate(
        Scene& scene, std::size_t animationIndex, float timeInSeconds);

    // Compatible fire-and-forget adapter: rejected candidates are a no-op.
    static void evaluate(Scene& scene, std::size_t animationIndex, float timeInSeconds);

    // Evaluate and smoothly blend two animations. blendFactor = 0.0 means 100% animA, 1.0 means 100% animB.
    // Endpoint/missing-animation fallback is retained; only the selected times
    // must be finite. A nonfinite blend factor rejects the complete candidate.
    [[nodiscard]] static bool tryEvaluateBlended(
        Scene& scene, std::size_t animIndexA, float timeA,
        std::size_t animIndexB, float timeB, float blendFactor);

    static void evaluateBlended(Scene& scene, std::size_t animIndexA, float timeA, std::size_t animIndexB, float timeB, float blendFactor);
};

} // namespace mgfx::scene
