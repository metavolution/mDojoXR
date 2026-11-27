// CPU admission contract: source-derived ownership and stored upload bytes must
// describe the same pose. No renderer, native transport or asset decoder needed.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/epsilon.hpp>

#include "mgfx/core/Log.h"
#include "mgfx/scene/Animator.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/DynamicInstance.h"

namespace {
using namespace mgfx::scene;
using mgfx::math::mat4;
using mgfx::math::vec3;

void require(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

mat4 translation(float x, float y = 0.0f, float z = 0.0f) {
    return glm::translate(mat4(1.0f), vec3(x, y, z));
}

Scene triangleScene() {
    Scene scene;
    MeshData mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].position = vec3(0, 0, 0);
    mesh.vertices[1].position = vec3(1, 0, 0);
    mesh.vertices[2].position = vec3(0, 1, 0);
    for (auto& vertex : mesh.vertices) {
        vertex.normal = vec3(0, 0, 1);
        vertex.tangent = {1, 0, 0, 1};
        vertex.joints = {0, 0, 0, 0};
        vertex.weights = {1, 0, 0, 0};
    }
    mesh.indices = {0, 1, 2};
    scene.meshes.push_back(std::move(mesh));
    return scene;
}

Scene placedSource() {
    Scene scene = triangleScene();
    scene.nodes.resize(2);
    scene.nodes[0].translation = vec3(2, 0, 0);
    scene.nodes[0].globalTransform = translation(2);
    scene.nodes[1].translation = vec3(5, 1, 0);
    scene.nodes[1].globalTransform = translation(5, 1);
    scene.rootNodes = {0}; // The retained joint root is not a selected draw root.
    Skin skin;
    skin.joints = {1};
    skin.inverseBindMatrices = {translation(-1)};
    scene.skins.push_back(std::move(skin));
    SceneObject object;
    object.mesh = 0;
    object.hasSkinning = true;
    object.skinIndex = 0;
    object.numJoints = 1;
    object.nodePose.nodeIndex = 0;
    object.nodePose.sceneFromPose = glm::scale(translation(10, 2, 3), vec3(2, .5f, 4));
    object.transform = object.nodePose.sceneFromPose * scene.nodes[0].globalTransform;
    scene.objects.push_back(std::move(object));
    // inverse(P * mesh) * P * joint * inverseBind = T(-2 + 5 - 1, 1, 0).
    scene.jointMatrices = {translation(2, 1)};
    return scene;
}

bool storedMismatchAt(const ValidationReport& report, std::size_t index) {
    const std::string where = "jointMatrices[" + std::to_string(index) + "]";
    return std::any_of(report.issues.begin(), report.issues.end(), [&](const auto& issue) {
        return issue.severity == IssueSeverity::Error && issue.where == where &&
               issue.message.find("stored palette disagrees with source skin pose") != std::string::npos;
    });
}

void placedSourceAndNonmutation() {
    auto scene = placedSource();
    require(!validateScene(scene).hasErrors(), "valid placement/inverse-bind palette rejected");
    scene.jointMatrices[0][0][1] = -0.0f;
    require(!validateScene(scene).hasErrors(), "signed zero must not become a pose disagreement");
    scene.jointMatrices[0][3].x = std::nextafter(2.0f, 3.0f);
    const auto saved = scene.jointMatrices;
    const auto* paletteStorage = scene.jointMatrices.data();
    const auto* objectStorage = scene.objects.data();
    const auto model = scene.objects[0].transform;
    const auto joint = scene.nodes[1].globalTransform;
    const auto report = validateScene(scene);
    require(report.errorCount() == 1 && storedMismatchAt(report, 0),
            "finite one-ULP palette disagreement passed admission");
    require(scene.jointMatrices == saved && scene.jointMatrices.data() == paletteStorage &&
            scene.objects.data() == objectStorage && scene.objects[0].transform == model &&
            scene.nodes[1].globalTransform == joint,
            "validation repaired or republished accepted scene state");

    scene = placedSource();
    scene.nodes[1].globalTransform = translation(6, 1);
    require(storedMismatchAt(validateScene(scene), 0), "stale palette survived a changed source pose");
}

void manualAndUnclaimedPalettes() {
    auto scene = placedSource();
    auto manual = scene.objects[0];
    manual.skinIndex = -1;
    manual.nodePose.nodeIndex = -1;
    manual.sourceNodeIndex = 1; // Provenance cannot grant source-pose ownership.
    manual.jointOffset = 1;
    scene.objects.push_back(manual);
    scene.jointMatrices.push_back(translation(123));
    scene.jointMatrices.push_back(translation(-42)); // Unclaimed finite padding.
    require(!validateScene(scene).hasErrors(), "manual or unclaimed finite palette was reinterpreted");
    scene.jointMatrices[0][3].x += .125f;
    const auto report = validateScene(scene);
    require(report.errorCount() == 1 && storedMismatchAt(report, 0),
            "manual coexistence concealed a source-backed mismatch");
    scene.objects.erase(scene.objects.begin());
    require(!validateScene(scene).hasErrors(), "manual-only scene invented a source palette contract");
}

void sharedPalettes() {
    auto scene = triangleScene();
    scene.nodes.resize(3);
    for (int i = 0; i < 3; ++i) {
        scene.nodes[i].translation = vec3(static_cast<float>(i + 1), 0, 0);
        scene.nodes[i].globalTransform = translation(static_cast<float>(i + 1));
    }
    Skin first;
    first.joints = {0, 1};
    Skin second;
    second.joints = {1, 2}; // One compatible overlapping entry.
    scene.skins = {first, second};
    SceneObject object;
    object.mesh = 0;
    object.hasSkinning = true;
    object.skinIndex = 0;
    object.numJoints = 2;
    scene.objects.push_back(object);
    object.skinIndex = 1;
    object.jointOffset = 1;
    scene.objects.push_back(object);
    scene.objects.push_back(scene.objects[0]); // Fully shared, same pose.
    scene.jointMatrices = {translation(1), translation(2), translation(3)};
    require(!validateScene(scene).hasErrors(), "compatible partial/full sharing rejected");
    std::reverse(scene.objects.begin(), scene.objects.end());
    require(!validateScene(scene).hasErrors(), "sharing admission depends on object order");
    scene.jointMatrices[1][3].x += .25f;
    const auto stale = validateScene(scene);
    require(stale.errorCount() == 1 && storedMismatchAt(stale, 1),
            "shared mismatch must identify one stored entry, not duplicate owning objects");
    scene.jointMatrices[1] = translation(2);
    scene.skins[1].joints[0] = 2;
    const auto conflict = validateScene(scene);
    require(conflict.hasErrors() && std::any_of(conflict.issues.begin(), conflict.issues.end(),
                [](const auto& issue) {
                    return issue.message.find("conflicting source-backed palette value") != std::string::npos;
                }), "stored-value admission weakened conflicting source ownership");
}

void boundedMismatchReports() {
    auto scene = triangleScene();
    scene.nodes.resize(8);
    Skin skin;
    for (int i = 0; i < 8; ++i) skin.joints.push_back(i);
    scene.skins.push_back(std::move(skin));
    SceneObject object;
    object.mesh = 0;
    object.hasSkinning = true;
    object.skinIndex = 0;
    object.numJoints = 8;
    scene.objects.push_back(object);
    scene.jointMatrices.assign(8, mat4(1.0f));
    require(!validateScene(scene).hasErrors(), "valid multi-joint fixture rejected");
    scene.jointMatrices.assign(8, translation(.25f));
    const auto report = validateScene(scene);
    require(report.errorCount() == 4, "stored-palette diagnostics exceeded their bounded admission budget");
    for (std::size_t i = 0; i < 4; ++i) {
        require(storedMismatchAt(report, i), "bounded mismatch report lost its exact palette index");
    }
}

void animatorProducerCompatibility() {
    auto scene = placedSource();
    Animation animation;
    AnimationSampler sampler;
    sampler.input = {0, 1};
    sampler.output = {5, 1, 0, 7, 1, 0};
    animation.samplers.push_back(sampler);
    animation.channels.push_back({0, 1, TargetPath::Translation});
    scene.animations.push_back(animation);
    animation.samplers[0].output = {7, 1, 0, 9, 1, 0};
    scene.animations.push_back(animation);
    require(Animator::tryEvaluate(scene, 0, .5f), "real single-pose producer rejected fixture");
    require(scene.jointMatrices[0] == translation(3, 1) && !validateScene(scene).hasErrors(),
            "accepted single pose disagrees with source-backed admission");
    require(Animator::tryEvaluateBlended(scene, 0, .5f, 1, .5f, .25f),
            "real blended-pose producer rejected fixture");
    require(scene.jointMatrices[0] == translation(3.5f, 1) && !validateScene(scene).hasErrors(),
            "accepted blended pose disagrees with source-backed admission");
}

void singleSkinnedInstancePlacement() {
    auto scene = placedSource();
    auto& object = scene.objects[0];
    object.jointOffset = 19;
    object.instanceTints = {{.5f, .75f, 2.0f, .25f}};
    object.instancePbrOverrides = {{.1f, .8f, 123.0f, 4.0f}};
    const auto instance = makeDynamicInstance(object);
    const mat4 placement = translation(-3, 4, 1);
    const auto point = mgfx::math::vec4(1, 2, -1, 1);
    const auto expected = placement * object.transform * point;
    const auto actual = placement * object.transform * instance.model * point;
    require(glm::all(glm::epsilonEqual(actual, expected, 1e-5f)),
            "single skinned instance applied the group transform twice");
    require(instance.baseColorTint == object.instanceTints[0] &&
                instance.pbrOverride.x == .1f && instance.pbrOverride.y == .8f &&
                instance.pbrOverride.w == 4.0f &&
                std::bit_cast<std::uint32_t>(instance.pbrOverride.z) == 19,
            "single skinned instance lost tint, PBR or local palette identity");
    object.instanceTints.clear();
    object.instancePbrOverrides.clear();
    require(needsSingleDynamicInstance(object),
            "single skinned object must retain its palette instance");
    const auto fallback = makeDynamicInstance(object);
    require(fallback.baseColorTint == mgfx::vk::kIdentityInstance.baseColorTint &&
                fallback.pbrOverride.x == -1.0f && fallback.pbrOverride.y == -1.0f &&
                fallback.pbrOverride.w == 0.0f &&
                std::bit_cast<std::uint32_t>(fallback.pbrOverride.z) == 19,
            "single skinned instance defaults changed");
}

void singleTranslucentInstanceOverrides() {
    SceneObject object;
    object.transform = translation(3, -2, 5);
    object.baseColorTint = {.5f, .75f, .25f, .8f};
    require(!needsSingleDynamicInstance(object),
            "unmodified translucent object must retain the identity-buffer path");

    object.instanceTints = {{2.0f, .25f, 1.0f, .5f}};
    require(needsSingleDynamicInstance(object), "authored tint requires an instance");
    auto instance = makeDynamicInstance(object);
    require(instance.model == mat4(1.0f) &&
                instance.baseColorTint == object.instanceTints[0] &&
                instance.pbrOverride == mgfx::vk::kIdentityInstance.pbrOverride &&
                object.baseColorTint * instance.baseColorTint ==
                    mgfx::math::vec4(1.0f, .1875f, .25f, .4f),
            "single translucent tint or group-relative placement was lost");

    object.instanceTints.clear();
    constexpr std::uint32_t reservedBits = 0x7fc12345u;
    object.instancePbrOverrides = {{.1f, .8f, std::bit_cast<float>(reservedBits), 3.0f}};
    require(needsSingleDynamicInstance(object), "authored PBR requires an instance");
    instance = makeDynamicInstance(object);
    require(instance.baseColorTint == mgfx::math::vec4(1.0f) &&
                instance.pbrOverride.x == .1f && instance.pbrOverride.y == .8f &&
                instance.pbrOverride.w == 3.0f &&
                std::bit_cast<std::uint32_t>(instance.pbrOverride.z) == reservedBits,
            "single translucent PBR override was lost or reinterpreted");

    object.instanceTints = {{.25f, .5f, 1.0f, 1.0f}};
    instance = makeDynamicInstance(object);
    require(instance.baseColorTint == object.instanceTints[0] &&
                instance.pbrOverride.w == 3.0f,
            "combined translucent tint and PBR overrides did not coexist");
}

void multipleDynamicInstancePacking() {
    SceneObject object;
    object.transform = translation(10, 2, -3);
    object.instanceTransforms = {translation(1, 0, 0), translation(0, 4, 0)};
    object.instanceTints = {{.5f, 2.0f, .25f, .75f}};
    object.instancePbrOverrides = {{.3f, .4f, 5.0f, 6.0f}};
    auto first = makeDynamicInstance(object, 0);
    auto second = makeDynamicInstance(object, 1);
    require(first.model == object.instanceTransforms[0] &&
                second.model == object.instanceTransforms[1] &&
                object.transform * first.model == translation(11, 2, -3) &&
                object.transform * second.model == translation(10, 6, -3),
            "dynamic instances lost their group-relative transforms");
    require(first.baseColorTint == object.instanceTints[0] &&
                first.pbrOverride == object.instancePbrOverrides[0] &&
                second.baseColorTint == mgfx::vk::kIdentityInstance.baseColorTint &&
                second.pbrOverride == mgfx::vk::kIdentityInstance.pbrOverride,
            "dynamic instance overrides or missing-entry defaults changed");
    object.hasSkinning = true;
    object.jointOffset = 37;
    first = makeDynamicInstance(object, 0);
    second = makeDynamicInstance(object, 1);
    require(std::bit_cast<std::uint32_t>(first.pbrOverride.z) == 37 &&
                std::bit_cast<std::uint32_t>(second.pbrOverride.z) == 37 &&
                first.pbrOverride.x == .3f && first.pbrOverride.w == 6.0f &&
                second.pbrOverride.x == -1.0f && second.pbrOverride.w == 0.0f,
            "dynamic skinned instances must share the palette while retaining PBR values");
}
} // namespace

int main() {
    mgfx::log::setSink([](auto, auto, auto) {}); // Rejections are asserted below.
    try {
        placedSourceAndNonmutation();
        manualAndUnclaimedPalettes();
        sharedPalettes();
        boundedMismatchReports();
        animatorProducerCompatibility();
        singleSkinnedInstancePlacement();
        singleTranslucentInstanceOverrides();
        multipleDynamicInstancePacking();
        std::puts("source_skin_palette_contract: PASS (8 behavioral groups)");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "source_skin_palette_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
