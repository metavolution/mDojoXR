#pragma once

#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SkinningTransform.h"

namespace mgfx::scene {

// Arithmetic only: callers own node-index admission and the pose transaction.
// Double multiplication is admitted once into the final float model value.
inline bool tryComposeObjectPoseTransform(const NodePoseBinding& binding,
                                         const math::mat4& nodeGlobal,
                                         math::mat4& output) noexcept {
    const glm::dmat4 placement(binding.sceneFromPose), global(nodeGlobal);
    if (binding.nodeIndex < 0 || !skinningMatrixRepresentable(placement) ||
        !skinningMatrixRepresentable(global)) return false;
    const glm::dmat4 candidate = placement * global;
    if (!skinningMatrixRepresentable(candidate)) return false;
    output = math::mat4(candidate);
    return true;
}

// Palette joints are expressed in retained pose coordinates. For bound models
// M = placement * meshGlobal, meshFromPose = inverse(M) * placement. Unbound
// models keep the legacy inverse(M) mapping. Admit output only as a whole.
inline bool tryPrepareObjectSkinningSpace(const SceneObject& object,
                                         const math::mat4& model,
                                         glm::dmat4& meshFromPose) noexcept {
    if (object.nodePose.nodeIndex < -1) return false;
    glm::dmat4 inverseModel;
    if (!tryInvertSkinningTransform(model, inverseModel)) return false;
    glm::dmat4 candidate = inverseModel;
    if (object.nodePose.nodeIndex >= 0) {
        const glm::dmat4 placement(object.nodePose.sceneFromPose);
        if (!skinningMatrixRepresentable(placement)) return false;
        candidate = inverseModel * placement;
    }
    if (!skinningMatrixRepresentable(candidate)) return false;
    meshFromPose = candidate;
    return true;
}

} // namespace mgfx::scene
