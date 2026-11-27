#include "mgfx/scene/SceneGeometryBounds.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/CameraFraming.h"
#include "mgfx/pbr/ViewUniformPacker.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace mgfx;
using namespace mgfx::scene;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

Vertex vertex(math::vec3 position) {
    Vertex value{};
    value.position = position;
    return value;
}

math::mat4 translated(math::vec3 value) { return glm::translate(math::mat4(1), value); }

std::vector<glm::dvec3> oracle(const Scene& scene, const math::mat4& placement,
                                const std::vector<std::vector<math::mat4>>& selectedInstances) {
    std::vector<glm::dvec3> points;
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
        const auto& object = scene.objects[i];
        for (const auto& instance : selectedInstances[i]) {
            // Engine's model composition is float; evaluate that resulting
            // matrix against the source point independently in double.
            const math::mat4 model = object.instanceAttributes.empty() && object.instanceTransforms.empty()
                ? placement * object.transform : placement * (object.transform * instance);
            for (const auto& source : scene.meshes[object.mesh].vertices)
                points.push_back(glm::dvec3(glm::dmat4(model) * glm::dvec4(source.position, 1.0)));
        }
    }
    return points;
}

void checkBounds(const SceneGeometryBounds& bounds, const std::vector<glm::dvec3>& points) {
    const auto sphere = bounds.boundingSphere();
    require(std::isfinite(sphere.radius) && sphere.radius >= 0, "sphere is nonfinite or negative");
    for (const auto& point : points) {
        for (int axis = 0; axis < 3; ++axis)
            require(double(bounds.minimum[axis]) <= point[axis] && point[axis] <= double(bounds.maximum[axis]),
                    "transformed source point outside AABB");
        require(glm::length(point - glm::dvec3(sphere.center)) <= double(sphere.radius) * (1.0 + 1e-12) + 1e-12,
                "transformed source point outside sphere");
    }
}

void checkFramed(const SceneGeometryBounds& bounds, const std::vector<glm::dvec3>& points) {
    Camera camera;
    camera.eye = {5, 3, 9}; camera.target = {0, 0, 0};
    constexpr float aspect = 0.65f;
    const auto fit = fitCameraToSphere(camera, bounds.boundingSphere(), aspect);
    require(fit.has_value(), "could not frame measured sphere");
    const auto resolved = pbr::resolveCameraViewMatrices(*fit, aspect);
    require(resolved.projectionClipPlanes.x == fit->znear && resolved.projectionClipPlanes.y == fit->zfar,
            "renderer changed measured-bound clip distances");
    for (const auto& point : points) {
        const auto clip = resolved.viewProjection * math::vec4(math::vec3(point), 1);
        require(clip.w > 0 && std::abs(clip.x) <= clip.w * 1.0001f &&
                std::abs(clip.y) <= clip.w * 1.0001f && clip.z >= -1e-5f &&
                clip.z <= clip.w * 1.0001f, "measured source vertex outside framed Vulkan view");
    }
}

void geometry() {
    Scene scene;
    MeshData mesh;
    mesh.vertices = {vertex({-1, -2, 0}), vertex({2, 0, 1}),
                     vertex({0, 3, -1}), vertex({7, -4, 5})};
    mesh.indices = {0, 1, 2}; // The last unindexed vertex must still contribute.
    scene.meshes.push_back(mesh);
    MeshData unused;
    unused.vertices.push_back(vertex({std::numeric_limits<float>::quiet_NaN(), 0, 0}));
    scene.meshes.push_back(unused); // Unreferenced malformed source is irrelevant.

    SceneObject plain; plain.mesh = 0; plain.transform = translated({3, -2, 1});
    SceneObject legacy; legacy.mesh = 0;
    legacy.transform = glm::rotate(translated({-4, 1, 2}), 0.7f, math::vec3(0, 1, 0));
    legacy.instanceTransforms = {translated({-10, 2, 0}), translated({6, -3, 2})};
    legacy.instanceTransforms[1] = glm::scale(legacy.instanceTransforms[1], math::vec3(-2, 0.5f, 3));
    SceneObject rich; rich.mesh = 0;
    rich.transform = glm::scale(translated({1, 4, -3}), math::vec3(1, 2, 0.5f));
    rich.transform[1][0] = 0.35f; // shear
    InstanceData first, second;
    first.model = translated({0, 6, -2});
    second.model = translated({5, -8, 1});
    second.model[2][1] = -0.4f;
    rich.instanceAttributes = {first, second};
    auto ignored = math::mat4(1);
    ignored[0][0] = std::numeric_limits<float>::quiet_NaN();
    rich.instanceTransforms = {ignored}; // Rich attributes take precedence.
    scene.objects = {plain, legacy, rich};
    const Scene before = scene;
    auto placement = glm::rotate(translated({3, -1, 7}), 0.35f, math::vec3(1, 0, 0));
    placement = glm::scale(placement, math::vec3(1.5f, 0.7f, -1.0f));
    const std::vector<std::vector<math::mat4>> instances = {
        {math::mat4(1)}, legacy.instanceTransforms, {first.model, second.model}};
    const auto points = oracle(scene, placement, instances);
    require(points.size() == 20, "fixture does not exercise all vertices and instances");
    Scene unindexedOnly;
    unindexedOnly.meshes.push_back(mesh);
    SceneObject one; one.mesh = 0;
    unindexedOnly.objects.push_back(one);
    const auto unindexed = measureSceneGeometryBounds(unindexedOnly);
    require(unindexed && unindexed->has_value() && (**unindexed).maximum.x >= 7.0f &&
            (**unindexed).minimum.y <= -4.0f, "unindexed source vertex was omitted");
    const auto result = measureSceneGeometryBounds(scene, placement, 20);
    require(result && result->has_value(), "valid transformed scene rejected");
    checkBounds(**result, points);
    checkFramed(**result, points);
    const auto tooSmall = measureSceneGeometryBounds(scene, placement, 19);
    require(!tooSmall && tooSmall.error() == SceneGeometryBoundsError::WorkLimitExceeded,
            "work limit did not reject below exact vertex-instance count");
    require(scene.meshes[0].vertices.size() == before.meshes[0].vertices.size() &&
            scene.meshes[0].vertices[3].position == before.meshes[0].vertices[3].position &&
            scene.objects[1].transform == before.objects[1].transform &&
            scene.objects[1].instanceTransforms == before.objects[1].instanceTransforms &&
            scene.objects[2].instanceAttributes[1].model == before.objects[2].instanceAttributes[1].model &&
            std::isnan(scene.objects[2].instanceTransforms[0][0][0]), "query mutated source scene");

    // Float addition is not associative: adoption groups the object and
    // selected instance before placement (1e8 + (-1e8 + 1) == 0).
    Scene rounding;
    rounding.meshes.emplace_back();
    rounding.meshes[0].vertices = {vertex({0, 0, 0})};
    SceneObject roundedObject; roundedObject.mesh = 0;
    roundedObject.transform = translated({-1e8f, 0, 0});
    roundedObject.instanceTransforms = {translated({1, 0, 0})};
    rounding.objects.push_back(roundedObject);
    const auto root = translated({1e8f, 0, 0});
    const auto oldModel = (root * roundedObject.transform) * roundedObject.instanceTransforms[0];
    const auto expectedModel = root * (roundedObject.transform * roundedObject.instanceTransforms[0]);
    require(oldModel[3].x == 1 && expectedModel[3].x == 0, "rounding control did not distinguish grouping");
    const auto rounded = measureSceneGeometryBounds(rounding, root);
    require(rounded && rounded->has_value() && (**rounded).minimum.x == 0 && (**rounded).maximum.x == 0,
            "instance composition did not match static adoption grouping");
    require((**rounded).boundingSphere().radius == 0, "single point sphere radius is not zero");
}

void invalidAndEmpty() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    Scene empty;
    auto none = measureSceneGeometryBounds(empty);
    require(none && !none->has_value(), "empty scene is not empty result");
    empty.meshes.emplace_back();
    SceneObject object; object.mesh = 0;
    empty.objects.push_back(object);
    none = measureSceneGeometryBounds(empty, math::mat4(1), 0);
    require(none && !none->has_value(), "empty referenced mesh is not empty result");
    auto ignoredInstance = math::mat4(1);
    ignoredInstance[0][0] = nan;
    empty.objects[0].instanceTransforms = {ignoredInstance};
    none = measureSceneGeometryBounds(empty, math::mat4(1), 0);
    require(none && !none->has_value(), "empty mesh traversed unused instance transforms");
    empty.objects[0].transform[0][0] = nan;
    none = measureSceneGeometryBounds(empty);
    require(!none && none.error() == SceneGeometryBoundsError::InvalidTransform,
            "empty mesh did not validate the object's transform");
    empty.objects[0].transform = math::mat4(1);
    auto invalidRoot = math::mat4(1); invalidRoot[0][3] = 1.0f;
    none = measureSceneGeometryBounds(empty, invalidRoot);
    require(!none && none.error() == SceneGeometryBoundsError::InvalidTransform,
            "empty mesh did not validate placement");

    Scene scene;
    scene.meshes.emplace_back();
    scene.meshes[0].vertices = {vertex({-1, 0, 0}), vertex({1, 2, 3})};
    scene.objects.push_back(object);
    const auto expect = [](const Scene& candidate, const math::mat4& placement,
                           std::size_t budget, SceneGeometryBoundsError error) {
        const auto result = measureSceneGeometryBounds(candidate, placement, budget);
        require(!result && result.error() == error, "wrong error or partial result");
    };
    const auto identity = math::mat4(1);
    auto bad = scene; bad.objects.push_back(object); bad.objects.back().mesh = 7;
    expect(bad, identity, 100, SceneGeometryBoundsError::InvalidMeshReference);
    bad = scene; bad.objects[0].mesh = -1;
    expect(bad, identity, 100, SceneGeometryBoundsError::InvalidMeshReference);
    bad = scene; bad.meshes[0].vertices[1].position.x = nan;
    expect(bad, identity, 100, SceneGeometryBoundsError::NonfinitePosition);
    bad = scene; bad.meshes.push_back(scene.meshes[0]);
    bad.meshes[1].vertices[1].position.x = nan;
    bad.objects.push_back(object); bad.objects[1].mesh = 1;
    expect(bad, identity, 100, SceneGeometryBoundsError::NonfinitePosition);
    bad = scene; bad.meshes[0].vertices[0].position.y = inf;
    expect(bad, identity, 100, SceneGeometryBoundsError::NonfinitePosition);
    bad = scene; bad.objects[0].transform[0][3] = 0.5f;
    expect(bad, identity, 100, SceneGeometryBoundsError::InvalidTransform);
    bad = scene; bad.objects[0].transform[1][1] = nan;
    expect(bad, identity, 100, SceneGeometryBoundsError::InvalidTransform);
    auto badPlacement = identity; badPlacement[3][3] = 0.0f;
    expect(scene, badPlacement, 100, SceneGeometryBoundsError::InvalidTransform);
    badPlacement = identity; badPlacement[3][0] = inf;
    expect(scene, badPlacement, 100, SceneGeometryBoundsError::InvalidTransform);
    bad = scene; bad.objects[0].instanceTransforms = {identity, identity};
    bad.objects[0].instanceTransforms[1][2][3] = 1.0f;
    expect(bad, identity, 100, SceneGeometryBoundsError::InvalidTransform);
    bad = scene; bad.objects[0].instanceAttributes.resize(2);
    bad.objects[0].instanceAttributes[1].model[1][0] = inf;
    expect(bad, identity, 100, SceneGeometryBoundsError::InvalidTransform);
    bad = scene; bad.objects[0].transform[0][0] = std::numeric_limits<float>::max();
    bad.meshes[0].vertices[0].position.x = -2.0f;
    expect(bad, identity, 100, SceneGeometryBoundsError::UnrepresentableBounds);
    expect(scene, identity, 1, SceneGeometryBoundsError::WorkLimitExceeded);

    // Finite AABB may have a diagonal too large for a finite float sphere.
    bad = scene;
    const float max = std::numeric_limits<float>::max();
    bad.meshes[0].vertices = {vertex({-max, -max, 0}), vertex({max, max, 0})};
    const auto huge = measureSceneGeometryBounds(bad);
    require(huge && huge->has_value() && std::isinf((**huge).boundingSphere().radius),
            "unrepresentable enclosing sphere must be absorbing");
    bad.meshes[0].vertices = {vertex({-max, 0, 0}), vertex({max, 0, 0})};
    const auto line = measureSceneGeometryBounds(bad);
    require(line && line->has_value() && (**line).boundingSphere().center == math::vec3(0) &&
            (**line).boundingSphere().radius == max, "representable maximum line sphere was lost");
}
}

int main() {
    try {
        geometry();
        invalidAndEmpty();
        std::cout << "scene geometry bounds: transformed oracle, budget, errors and framing passed\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
