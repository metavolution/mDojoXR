#include "mgfx/scene/Animator.h"
#include "mgfx/scene/ObjectPoseBinding.h"
#include "mgfx/scene/SkinningTransform.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace mgfx::scene {
namespace {

// Private scratch only: neither animation sampling nor blending writes the
// accepted Scene. Both entry points start from the same authored local pose.
struct LocalPose {
    explicit LocalPose(const Scene& scene)
        : translations(scene.nodes.size()), rotations(scene.nodes.size()),
          scales(scene.nodes.size()) {
        for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
            translations[i] = scene.nodes[i].translation;
            rotations[i] = scene.nodes[i].rotation;
            scales[i] = scene.nodes[i].scale;
        }
    }

    std::vector<math::vec3> translations;
    std::vector<math::quat> rotations;
    std::vector<math::vec3> scales;
};

static float getInterpolationFactor(float t, float tMin, float tMax) {
    if (tMax <= tMin) return 0.0f;
    return std::clamp((t - tMin) / (tMax - tMin), 0.0f, 1.0f);
}

template <typename T>
static void evaluateStep(const T& v0, T& res) noexcept {
    res = v0;
}

// glTF tangents are derivatives per second: multiply by interval duration,
// then use Hermite basis weights. Sample raw quaternion components too;
// normalization belongs after interpolation, without changing authored signs.
static bool sampleCubic(const AnimationSampler& sampler, std::size_t firstOffset,
                        std::size_t nextOffset, std::size_t components,
                        double u, double duration, std::array<double, 4>& result) {
    const double u2 = u * u, u3 = u2 * u;
    const double h00 = 2 * u3 - 3 * u2 + 1;
    const double h10 = u3 - 2 * u2 + u;
    const double h01 = -2 * u3 + 3 * u2;
    const double h11 = u3 - u2;
    if (!std::isfinite(duration) || duration <= 0) return false;
    for (std::size_t c = 0; c < components; ++c) {
        // Avoid sampling unused tangents at the exact endpoints.
        if (u <= 0) result[c] = sampler.output[firstOffset + c];
        else if (u >= 1) result[c] = sampler.output[nextOffset + c];
        else result[c] = h00 * sampler.output[firstOffset + c] +
                        duration * h10 * sampler.output[firstOffset + components + c] +
                        h01 * sampler.output[nextOffset + c] +
                        duration * h11 * sampler.output[nextOffset - components + c];
        if (!std::isfinite(result[c])) return false;
    }
    return true;
}

static void evaluateChannel(const AnimationChannel& channel,
                            const AnimationSampler& sampler,
                            float time,
                            std::vector<math::vec3>& translations,
                            std::vector<math::quat>& rotations,
                            std::vector<math::vec3>& scales) {
    if (sampler.input.empty() || sampler.output.empty() || !std::isfinite(time)) return;
    const std::size_t components = channel.targetPath == TargetPath::Rotation ? 4u :
        (channel.targetPath == TargetPath::Translation || channel.targetPath == TargetPath::Scale ? 3u : 0u);
    if (components == 0) return; // Morph weights are not evaluated by this TRS consumer.
    const bool cubic = sampler.interpolation == Interpolation::CubicSpline;
    if (cubic && sampler.input.size() < 2) return;
    const std::size_t valuesPerKey = components * (cubic ? 3u : 1u);
    if (sampler.output.size() % valuesPerKey != 0 ||
        sampler.output.size() / valuesPerKey != sampler.input.size()) return;

    // Boundary conditions
    if (time <= sampler.input.front()) {
        time = sampler.input.front();
    }
    if (time >= sampler.input.back()) {
        time = sampler.input.back();
    }

    // Find keyframes
    std::size_t k = 0;
    for (std::size_t i = 0; i < sampler.input.size() - 1; ++i) {
        if (time >= sampler.input[i] && time < sampler.input[i + 1]) {
            k = i;
            break;
        }
    }

    if (time >= sampler.input.back()) k = sampler.input.size() - 1;
    const std::size_t next = std::min(k + 1, sampler.input.size() - 1);
    // The authored value is the middle entry of each cubic triple.
    const std::size_t firstOffset = k * valuesPerKey + (cubic ? components : 0u);
    const std::size_t nextOffset = next * valuesPerKey + (cubic ? components : 0u);
    float tMin = sampler.input[k];
    float tMax = sampler.input[next];
    float t = getInterpolationFactor(time, tMin, tMax);

    auto target = channel.targetNode;
    if (target < 0 || target >= static_cast<int>(translations.size())) return;

    if (channel.targetPath == TargetPath::Translation || channel.targetPath == TargetPath::Scale) {
        math::vec3 v0(sampler.output[firstOffset], sampler.output[firstOffset + 1], sampler.output[firstOffset + 2]);
        math::vec3 v1(sampler.output[nextOffset], sampler.output[nextOffset + 1], sampler.output[nextOffset + 2]);
        
        math::vec3 res = v0;
        if (sampler.interpolation == Interpolation::Linear) {
            res = glm::mix(v0, v1, t);
        } else if (sampler.interpolation == Interpolation::Step) {
            evaluateStep(v0, res);
        } else if (cubic && next != k) {
            std::array<double, 4> value{};
            if (!sampleCubic(sampler, firstOffset, nextOffset, components, t,
                             static_cast<double>(tMax) - tMin, value)) return;
            // Double intermediates allow tangent products to cancel without
            // premature float overflow. Publish only representable poses.
            for (std::size_t c = 0; c < components; ++c)
                if (std::abs(value[c]) > std::numeric_limits<float>::max()) return;
            res = math::vec3(static_cast<float>(value[0]), static_cast<float>(value[1]),
                             static_cast<float>(value[2]));
        }
        if (!std::isfinite(res.x) || !std::isfinite(res.y) || !std::isfinite(res.z)) return;
        if (channel.targetPath == TargetPath::Translation) translations[target] = res;
        else scales[target] = res;
    } 
    else if (channel.targetPath == TargetPath::Rotation) {
        math::quat q0(sampler.output[firstOffset + 3], sampler.output[firstOffset], sampler.output[firstOffset + 1], sampler.output[firstOffset + 2]);
        math::quat q1(sampler.output[nextOffset + 3], sampler.output[nextOffset], sampler.output[nextOffset + 1], sampler.output[nextOffset + 2]);
        const float length0 = glm::dot(q0, q0), length1 = glm::dot(q1, q1);
        if (!std::isfinite(length0) || !std::isfinite(length1) || length0 <= 0.0f || length1 <= 0.0f) return;
        q0 = glm::normalize(q0);
        q1 = glm::normalize(q1);

        math::quat res = q0;
        if (sampler.interpolation == Interpolation::Linear) {
            res = glm::slerp(q0, q1, t);
        } else if (sampler.interpolation == Interpolation::Step) {
            evaluateStep(q0, res);
        } else if (cubic && next != k) {
            std::array<double, 4> value{};
            if (!sampleCubic(sampler, firstOffset, nextOffset, components, t,
                             static_cast<double>(tMax) - tMin, value)) return;
            const double lengthSquared = value[0] * value[0] + value[1] * value[1] +
                                         value[2] * value[2] + value[3] * value[3];
            if (!std::isfinite(lengthSquared) || lengthSquared <= 0) return;
            const double inverseLength = 1.0 / std::sqrt(lengthSquared);
            res = math::quat(static_cast<float>(value[3] * inverseLength),
                             static_cast<float>(value[0] * inverseLength),
                             static_cast<float>(value[1] * inverseLength),
                             static_cast<float>(value[2] * inverseLength));
        }
        const float resultLength = glm::dot(res, res);
        if (!std::isfinite(resultLength) || resultLength <= 0) return;
        rotations[target] = res;
    }
}

static bool prepareNodeGlobals(const Scene& scene, const LocalPose& pose,
                               std::vector<math::mat4>& globals) {
    struct Visit { std::size_t node; std::size_t parent; };
    const std::size_t nodeCount = scene.nodes.size();
    if (nodeCount > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
        return false;
    std::vector<Visit> pending;
    pending.reserve(nodeCount);
    std::vector<std::uint8_t> discovered(nodeCount, 0);

    // Draw selection is not pose selection. Validate its roots independently,
    // then reuse the bitmap for traversal of the complete retained forest.
    for (int root : scene.rootNodes) {
        if (root < 0 || static_cast<std::size_t>(root) >= nodeCount) return false;
        const auto index = static_cast<std::size_t>(root);
        if (scene.nodes[index].parent != -1 || discovered[index]) return false;
        discovered[index] = 1;
    }
    std::fill(discovered.begin(), discovered.end(), 0);

    const auto enqueue = [&](std::int32_t nodeId, std::size_t parent) {
        if (nodeId < 0 || static_cast<std::size_t>(nodeId) >= nodeCount) return false;
        const auto index = static_cast<std::size_t>(nodeId);
        const std::int32_t declaredParent = parent == nodeCount
            ? -1 : static_cast<std::int32_t>(parent);
        // A tree node has one path from a retained forest root. Both ownership
        // directions must agree; stale parent fields cannot select an old pose.
        if (scene.nodes[index].parent != declaredParent || discovered[index]) return false;
        discovered[index] = 1;
        pending.push_back({index, parent});
        return true;
    };
    for (std::size_t i = 0; i < nodeCount; ++i) {
        const std::int32_t parent = scene.nodes[i].parent;
        if (parent == -1) {
            if (!enqueue(static_cast<std::int32_t>(i), nodeCount)) return false;
        } else if (parent < -1 || static_cast<std::size_t>(parent) >= nodeCount) {
            return false;
        }
    }

    std::size_t visited = 0;
    while (!pending.empty()) {
        const Visit visit = pending.back();
        pending.pop_back();
        const Node& node = scene.nodes[visit.node];
        glm::dmat4 local(1.0);
        if (node.useMatrix) {
            local = glm::dmat4(node.matrix);
        } else {
            local = glm::translate(local, glm::dvec3(pose.translations[visit.node]));
            local *= glm::mat4_cast(glm::dquat(pose.rotations[visit.node]));
            local = glm::scale(local, glm::dvec3(pose.scales[visit.node]));
        }
        const glm::dmat4 parent = visit.parent == nodeCount
            ? glm::dmat4(1.0) : glm::dmat4(globals[visit.parent]);
        const glm::dmat4 candidate = parent * local;
        if (!skinningMatrixRepresentable(candidate)) return false;
        globals[visit.node] = math::mat4(candidate);
        ++visited;
        for (int child : node.children)
            if (!enqueue(child, visit.node)) return false;
    }
    // An orphan or rootless cycle cannot hide in an unselected component.
    return visited == nodeCount;
}

static void evaluateAnimationToTRS(const Scene& scene, std::size_t animationIndex, float timeInSeconds,
                                   std::vector<math::vec3>& translations,
                                   std::vector<math::quat>& rotations,
                                   std::vector<math::vec3>& scales) {
    if (animationIndex >= scene.animations.size()) return;
    const auto& anim = scene.animations[animationIndex];
    for (const auto& channel : anim.channels) {
        if (channel.samplerIndex < 0 || channel.samplerIndex >= static_cast<int>(anim.samplers.size())) continue;
        const auto& sampler = anim.samplers[channel.samplerIndex];
        evaluateChannel(channel, sampler, timeInSeconds, translations, rotations, scales);
    }
}

static bool prepareObjectTransforms(const Scene& scene,
                                    const std::vector<math::mat4>& globals,
                                    std::vector<math::mat4>& transforms) {
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
        const SceneObject& object = scene.objects[i];
        const std::int32_t node = object.nodePose.nodeIndex;
        if (node == -1) {
            if (!skinningMatrixRepresentable(glm::dmat4(object.transform))) return false;
            transforms[i] = object.transform;
        } else {
            if (node < -1 || static_cast<std::size_t>(node) >= globals.size()) return false;
            if (!tryComposeObjectPoseTransform(object.nodePose,
                    globals[static_cast<std::size_t>(node)], transforms[i])) return false;
        }
    }
    return true;
}

static bool prepareSkinningMatrices(const Scene& scene,
                                   const std::vector<math::mat4>& globals,
                                   const std::vector<math::mat4>& transforms,
                                   std::vector<math::mat4>& matrices) {
    // A palette slot can have multiple compatible users, but no last-writer
    // authority. Claims are reset for each complete single/blended candidate.
    std::vector<std::uint8_t> claimed(matrices.size(), 0);
    for (std::size_t objectIndex = 0; objectIndex < scene.objects.size(); ++objectIndex) {
        const auto& obj = scene.objects[objectIndex];
        if (!obj.hasSkinning) continue;
        if (obj.skinIndex < 0 || static_cast<std::size_t>(obj.skinIndex) >= scene.skins.size())
            return false;
        const auto& skin = scene.skins[static_cast<std::size_t>(obj.skinIndex)];
        const std::size_t begin = obj.jointOffset;
        if (skin.joints.empty() || skin.joints.size() != obj.numJoints ||
            begin > matrices.size() || skin.joints.size() > matrices.size() - begin)
            return false;

        glm::dmat4 meshFromPose;
        if (!tryPrepareObjectSkinningSpace(obj, transforms[objectIndex], meshFromPose))
            return false;
        for (std::size_t j = 0; j < skin.joints.size(); ++j) {
            const int joint = skin.joints[j];
            if (joint < 0 || static_cast<std::size_t>(joint) >= globals.size()) return false;
            const math::mat4 bind = j < skin.inverseBindMatrices.size()
                ? skin.inverseBindMatrices[j] : math::mat4(1.0f);
            math::mat4 candidate;
            if (!tryComposeSkinningMatrix(meshFromPose, globals[static_cast<std::size_t>(joint)],
                                          bind, candidate) ||
                !tryAdmitSkinningMatrixWrite(matrices, claimed, begin + j, candidate))
                return false;
        }
    }
    return true;
}

static bool publishPose(Scene& scene, const LocalPose& pose) {
    // Allocate all scratch before mutation; a rejected hierarchy, inverse or
    // product cannot expose a half-updated pose. Unused palette entries remain.
    // Full visitation writes every candidate, and each parent is prepared
    // before its children. No previous node-global copy is needed.
    std::vector<math::mat4> globals(scene.nodes.size());
    std::vector<math::mat4> transforms(scene.objects.size());
    std::vector<math::mat4> matrices = scene.jointMatrices;
    if (!prepareNodeGlobals(scene, pose, globals) ||
        !prepareObjectTransforms(scene, globals, transforms) ||
        !prepareSkinningMatrices(scene, globals, transforms, matrices)) return false;

    // Synchronous value publication has no allocation or callbacks. Keep the
    // existing palette storage stable for consumers; no Scene copy or swap.
    for (std::size_t i = 0; i < scene.nodes.size(); ++i)
        scene.nodes[i].globalTransform = globals[i];
    for (std::size_t i = 0; i < scene.objects.size(); ++i)
        scene.objects[i].transform = transforms[i];
    std::copy(matrices.begin(), matrices.end(), scene.jointMatrices.begin());
    return true;
}

// Fallback / standalone skinning matrix calculation matching experimental
[[maybe_unused]] static void computeSkinningMatrices(Scene& scene) {
    for (const auto& obj : scene.objects) {
        if (!obj.hasSkinning || obj.skinIndex < 0 || obj.skinIndex >= static_cast<int>(scene.skins.size())) continue;
        const auto& skin = scene.skins[static_cast<std::size_t>(obj.skinIndex)];
        
        math::mat4 invWorld = glm::inverse(obj.transform);
        for (std::size_t j = 0; j < skin.joints.size(); ++j) {
            int jointNode = skin.joints[j];
            math::mat4 globalJ = (jointNode >= 0 && jointNode < static_cast<int>(scene.nodes.size())) 
                                 ? scene.nodes[static_cast<std::size_t>(jointNode)].globalTransform 
                                 : math::mat4(1.0f);
            math::mat4 ibm = (j < skin.inverseBindMatrices.size()) ? skin.inverseBindMatrices[j] : math::mat4(1.0f);
            
            math::mat4 jointMat = invWorld * globalJ * ibm;
            
            std::size_t offset = obj.jointOffset + j;
            if (offset < scene.jointMatrices.size()) {
                scene.jointMatrices[offset] = jointMat;
            }
        }
    }
}

} // namespace

bool Animator::tryEvaluate(Scene& scene, std::size_t animationIndex, float timeInSeconds) {
    if (animationIndex >= scene.animations.size() || !std::isfinite(timeInSeconds)) return false;

    LocalPose pose(scene);
    evaluateAnimationToTRS(scene, animationIndex, timeInSeconds,
                           pose.translations, pose.rotations, pose.scales);
    return publishPose(scene, pose);
}

bool Animator::tryEvaluateBlended(Scene& scene, std::size_t animIndexA, float timeA,
                                 std::size_t animIndexB, float timeB, float blendFactor) {
    if (!std::isfinite(blendFactor)) return false;
    if (blendFactor <= 0.0f || animIndexB >= scene.animations.size()) {
        return tryEvaluate(scene, animIndexA, timeA);
    }
    if (blendFactor >= 1.0f || animIndexA >= scene.animations.size()) {
        return tryEvaluate(scene, animIndexB, timeB);
    }
    if (!std::isfinite(timeA) || !std::isfinite(timeB)) return false;

    LocalPose poseA(scene);
    LocalPose poseB = poseA;

    evaluateAnimationToTRS(scene, animIndexA, timeA, poseA.translations, poseA.rotations, poseA.scales);
    evaluateAnimationToTRS(scene, animIndexB, timeB, poseB.translations, poseB.rotations, poseB.scales);

    for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
        poseA.translations[i] = glm::mix(poseA.translations[i], poseB.translations[i], blendFactor);
        poseA.rotations[i] = glm::slerp(poseA.rotations[i], poseB.rotations[i], blendFactor);
        poseA.scales[i] = glm::mix(poseA.scales[i], poseB.scales[i], blendFactor);
    }
    return publishPose(scene, poseA);
}

void Animator::evaluate(Scene& scene, std::size_t animationIndex, float timeInSeconds) {
    (void)tryEvaluate(scene, animationIndex, timeInSeconds);
}

void Animator::evaluateBlended(Scene& scene, std::size_t animIndexA, float timeA,
                               std::size_t animIndexB, float timeB, float blendFactor) {
    (void)tryEvaluateBlended(scene, animIndexA, timeA, animIndexB, timeB, blendFactor);
}

} // namespace mgfx::scene
