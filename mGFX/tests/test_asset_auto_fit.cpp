#include "mgfx/scene/asset_inspect/AutoFit.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace mgfx;
using namespace mgfx::scene;
using namespace mgfx::scene::asset_inspect;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
Vertex vertex(math::vec3 position) { Vertex v{}; v.position = position; return v; }
math::mat4 translate(math::vec3 p) { return glm::translate(math::mat4(1), p); }
bool close(float a, float b, float tolerance = 1e-4f) {
    return std::abs(a - b) <= tolerance * std::max({1.0f, std::abs(a), std::abs(b)});
}
bool finite(const math::quat& q) {
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}
bool sameFit(const AutoFit& a, const AutoFit& b) {
    return a.meshCentre == b.meshCentre && a.uniformScale == b.uniformScale &&
        a.uprightRot == b.uprightRot && a.extraRot == b.extraRot && a.axisScale == b.axisScale &&
        a.extraScaleMul == b.extraScaleMul && a.pcaYDot == b.pcaYDot &&
        a.skippedPca == b.skippedPca && a.appliedUpright == b.appliedUpright &&
        a.appliedExtraRot == b.appliedExtraRot && a.appliedAxisScale == b.appliedAxisScale &&
        a.appliedExtraScaleMul == b.appliedExtraScaleMul;
}
bool isDefault(const AutoFit& f) {
    return sameFit(f, AutoFit{});
}
void expectFailure(const Scene& scene, std::string_view label, float target,
                   AutoFitError expected, const char* message) {
    const auto result = tryComputeAutoFit(scene, label, target);
    require(!result && result.error() == expected, message);
    require(isDefault(computeAutoFit(scene, label, target)),
            "checked failure did not produce the complete compatibility default");
}
void expectMatchingSuccess(const Scene& scene, std::string_view label, float target) {
    const auto result = tryComputeAutoFit(scene, label, target);
    require(result.has_value(), "valid geometry was rejected by checked fit");
    require(sameFit(*result, computeAutoFit(scene, label, target)),
            "checked and compatibility fits differ in at least one field");
}
void requireFinite(const AutoFit& f) {
    require(std::isfinite(f.meshCentre.x) && std::isfinite(f.meshCentre.y) &&
            std::isfinite(f.meshCentre.z) && std::isfinite(f.uniformScale) && f.uniformScale > 0 &&
            finite(f.uprightRot) && finite(f.extraRot) && std::isfinite(f.pcaYDot), "nonfinite fit");
}

Scene instanced() {
    Scene s;
    MeshData mesh;
    mesh.vertices = {vertex({-1, -0.2f, 0.4f}), vertex({0, 1.0f, -1}),
                     vertex({1, 0.3f, 0}), vertex({3, -0.5f, 2})};
    mesh.indices = {0, 1, 2}; // The last source vertex is deliberately unindexed.
    s.meshes.push_back(mesh);
    SceneObject a; a.mesh = 0;
    const auto root = glm::rotate(translate({1, 2, -3}), 0.3f, math::vec3(0, 1, 0));
    a.transform = glm::scale(root * translate({3, -2, 1}), math::vec3(2, 0.5f, -1));
    a.transform[1][0] += 0.3f; // shear and reflected, nonuniform scale.
    a.instanceTransforms = {translate({-8, 1, 0}), translate({4, -3, 2})};
    SceneObject b; b.mesh = 0; b.transform = root * translate({-3, 4, 2});
    InstanceData first, second;
    first.model = translate({20, -1, 0});
    second.model = glm::scale(translate({-5, 2, 5}), math::vec3(0.5f, 2, 1));
    b.instanceAttributes = {first, second};
    auto ignored = math::mat4(1); ignored[0][0] = std::numeric_limits<float>::quiet_NaN();
    b.instanceTransforms = {ignored};
    SceneObject c; c.mesh = 0; c.transform = root * translate({0, -4, 1});
    s.objects = {a, b, c};
    return s;
}

// Independent explicit expansion: each selected instance becomes a distinct
// mesh of transformed vertices, with no source object/instance transforms.
Scene expanded(const Scene& source) {
    Scene result;
    const std::vector<std::vector<math::mat4>> models = {
        {source.objects[0].transform * source.objects[0].instanceTransforms[0],
         source.objects[0].transform * source.objects[0].instanceTransforms[1]},
        {source.objects[1].transform * source.objects[1].instanceAttributes[0].model,
         source.objects[1].transform * source.objects[1].instanceAttributes[1].model},
        {source.objects[2].transform}};
    for (const auto& perObject : models) for (const auto& model : perObject) {
        MeshData mesh;
        for (const auto& v : source.meshes[0].vertices)
            mesh.vertices.push_back(vertex(math::vec3(model * math::vec4(v.position, 1))));
        SceneObject object; object.mesh = static_cast<MeshIndex>(result.meshes.size());
        result.meshes.push_back(std::move(mesh));
        result.objects.push_back(object);
    }
    return result;
}

void instanceEquivalence() {
    const Scene original = instanced();
    expectMatchingSuccess(original, "ordinary", 3.0f);
    const Scene reference = expanded(original);
    const auto fit = computeAutoFit(original, "ordinary", 3.0f);
    const auto expected = computeAutoFit(reference, "ordinary", 3.0f);
    requireFinite(fit); requireFinite(expected);
    for (int i = 0; i < 3; ++i) require(close(fit.meshCentre[i], expected.meshCentre[i]), "instance centre differs from expanded scene");
    require(close(fit.uniformScale, expected.uniformScale) && close(fit.pcaYDot, expected.pcaYDot, 2e-4f) &&
            fit.appliedUpright == expected.appliedUpright &&
            std::abs(glm::dot(fit.uprightRot, expected.uprightRot)) > 0.9999f,
            "instance scale or PCA differs from expanded scene");
    const math::vec3 cell(8, -2, 3);
    const auto matrix = autoFitMatrix(fit, cell);
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        require(std::isfinite(matrix[c][r]), "auto fit matrix is nonfinite");
    const auto mapped = math::vec3(matrix * math::vec4(fit.meshCentre, 1));
    require(glm::length(mapped - cell) < 1e-4f, "fit centre did not map to cell centre");
}

void dominantInstances() {
    Scene s;
    s.meshes.emplace_back();
    s.meshes[0].vertices = {vertex({0, -2, 0}), vertex({0, 2, 0})};
    SceneObject object; object.mesh = 0;
    object.instanceTransforms = {translate({-30, 0, 0}), translate({30, 0, 0})};
    s.objects.push_back(object);
    const auto f = computeAutoFit(s, "asset", 1.0f);
    requireFinite(f);
    require(f.appliedUpright && !f.skippedPca && std::abs(f.pcaYDot) < 0.05f,
            "PCA ignored dominant horizontal instance distribution");
    const auto rotated = f.uprightRot * math::vec3(1, 0, 0);
    require(std::abs(rotated.y) > 0.999f, "upright rotation does not align horizontal axis to Y");
    require(close(f.uniformScale, 1.0f / 30.0f), "instance extent not used for scale");

    // Float covariance squares overflow at this scale; double Welford remains finite.
    s.objects[0].instanceTransforms = {translate({-1e20f, 0, 0}), translate({1e20f, 0, 0})};
    const auto huge = computeAutoFit(s, "asset", 1.0f);
    requireFinite(huge);
    require(huge.appliedUpright && std::abs(huge.pcaYDot) < 0.05f && huge.uniformScale < 2e-20f,
            "large finite covariance was lost or overflowed");

    // The largest diagonal is X, but the Y/-Z eigenvector has larger
    // variance and is orthogonal to both X and the old (1,1,1) seed.
    const float r = std::sqrt(6.0f);
    Scene trap;
    trap.meshes.emplace_back();
    trap.meshes[0].vertices = {vertex({3, 0, 0}), vertex({-3, 0, 0}),
        vertex({0, r, -r}), vertex({0, -r, r})};
    SceneObject trapObject; trapObject.mesh = 0; trap.objects.push_back(trapObject);
    const auto axisFit = computeAutoFit(trap, "asset", 1.0f);
    requireFinite(axisFit);
    const auto dominant = glm::normalize(math::vec3(0, 1, -1));
    require(axisFit.appliedUpright && close(axisFit.pcaYDot, dominant.y, 1e-4f) &&
            glm::dot(axisFit.uprightRot * dominant, math::vec3(0, 1, 0)) > 0.9999f,
            "PCA missed dominant correlated Y/-Z axis");

    // The 256-unit offsets remain exact in double at 2^60; accumulating a
    // large absolute mean nonetheless loses enough precision to tip the axis.
    Scene shifted;
    shifted.meshes.emplace_back();
    shifted.meshes[0].vertices = {vertex({-256, 0, 0}), vertex({768, -256, 0}),
        vertex({256, 768, 0}), vertex({256, 768, 0}), vertex({768, 768, 0})};
    SceneObject shiftedObject; shiftedObject.mesh = 0; shifted.objects.push_back(shiftedObject);
    const auto originFit = computeAutoFit(shifted, "asset", 1.0f);
    shifted.objects[0].transform = translate({std::ldexp(1.0f, 60), std::ldexp(1.0f, 60), 0});
    const auto shiftedFit = computeAutoFit(shifted, "asset", 1.0f);
    requireFinite(originFit); requireFinite(shiftedFit);
    require(originFit.pcaYDot > 0.98f && originFit.pcaYDot < 0.985f && !originFit.appliedUpright &&
            !shiftedFit.appliedUpright && std::abs(originFit.pcaYDot - shiftedFit.pcaYDot) < 1e-4f,
            "PCA changed under exact large translation");
}

void invalidAndOverrides() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    Scene empty;
    expectFailure(empty, "room", 1, AutoFitError::EmptyGeometry, "empty scene did not report EmptyGeometry");
    Scene s = instanced();
    for (float target : {0.0f, -1.0f, nan, inf, -inf})
        expectFailure(s, "room", target, AutoFitError::InvalidTargetHalfExtent,
                      "invalid target did not report InvalidTargetHalfExtent");
    auto bad = s; bad.objects.push_back(bad.objects[0]); bad.objects.back().mesh = 500;
    expectFailure(bad, "room", 1, AutoFitError::InvalidMeshReference,
                  "checked invalid late mesh did not report InvalidMeshReference");
    bad = s; bad.meshes[0].vertices[1].position.x = nan;
    expectFailure(bad, "room", 1, AutoFitError::NonfinitePosition,
                  "nonfinite vertex did not report NonfinitePosition");
    bad = s; bad.objects[0].instanceTransforms[1][0][3] = 1;
    expectFailure(bad, "room", 1, AutoFitError::InvalidTransform,
                  "projective instance did not report InvalidTransform");
    bad = s; bad.objects[2].transform[0][0] = inf;
    expectFailure(bad, "room", 1, AutoFitError::InvalidTransform,
                  "nonfinite transform did not report InvalidTransform");
    Scene point;
    point.meshes.emplace_back(); point.meshes[0].vertices = {vertex({2, 3, 4})};
    SceneObject object; object.mesh = 0; point.objects.push_back(object);
    expectFailure(point, "room", 1, AutoFitError::CoincidentGeometry,
                  "point did not report CoincidentGeometry");
    // Conservative float bounds can widen a translated constant point. Fit
    // degeneracy must follow the underlying positions, including when PCA is skipped.
    point.meshes[0].vertices = {vertex({1, 0, 0})};
    point.objects[0].transform = translate({1, 0, 0});
    for (std::string_view label : {"asset", "room"})
        expectFailure(point, label, 1, AutoFitError::CoincidentGeometry,
                      "translated point did not report CoincidentGeometry");
    point.meshes[0].vertices = {vertex({1, 0, 0}), vertex({1, 0, 0}), vertex({1, 0, 0})};
    for (std::string_view label : {"asset", "room"})
        expectFailure(point, label, 1, AutoFitError::CoincidentGeometry,
                      "repeated points did not report CoincidentGeometry");
    Scene small = point;
    small.meshes[0].vertices = {vertex({-0.25f, 0, 0}), vertex({0.25f, 0, 0})};
    expectFailure(small, "room", std::numeric_limits<float>::max(), AutoFitError::UnrepresentableFit,
                  "overflowing fit scale did not report UnrepresentableFit");
    expectFailure(small, "room", std::numeric_limits<float>::max() / 8.0f, AutoFitError::UnrepresentableFit,
                  "room multiplier overflow did not report UnrepresentableFit");
    Scene outOfBounds = small;
    outOfBounds.objects[0].transform[0][0] = std::numeric_limits<float>::max();
    outOfBounds.meshes[0].vertices[0].position.x = -2.0f;
    expectFailure(outOfBounds, "room", 1, AutoFitError::UnrepresentableBounds,
                  "overflowing transformed coordinate did not report UnrepresentableBounds");
    Scene far = point;
    const float distant = 1e38f;
    far.meshes[0].vertices = {vertex({distant, 0, 0}),
        vertex({std::nextafter(distant, inf), 0, 0})};
    expectFailure(far, "asset", 1e33f, AutoFitError::UnrepresentableFit,
                  "nonfinite centred matrix did not report UnrepresentableFit");

    // 4097 vertices * 4096 instances exceeds the default 16M work cap with
    // under a megabyte of fixture storage; no expanded geometry is created.
    Scene over;
    over.meshes.emplace_back(); over.meshes[0].vertices.resize(4097);
    SceneObject many; many.mesh = 0; many.instanceTransforms.resize(4096, math::mat4(1));
    over.objects.push_back(std::move(many));
    expectFailure(over, "room", 1, AutoFitError::WorkLimitExceeded,
                  "over-budget geometry did not report WorkLimitExceeded");

    // A valid identity-like result must not be mistaken for the failure fallback.
    Scene identity;
    identity.meshes.emplace_back();
    identity.meshes[0].vertices = {vertex({0, -1, 0}), vertex({0, 1, 0})};
    identity.objects.push_back(object);
    const auto identityFit = tryComputeAutoFit(identity, "asset", 1);
    require(identityFit.has_value() && isDefault(*identityFit),
            "valid identity-like geometry was not returned as a successful default-valued fit");
    expectMatchingSuccess(identity, "asset", 1);

    const auto room = computeAutoFit(s, "MY_ROOM.GLB", 1);
    requireFinite(room);
    require(room.skippedPca && !room.appliedUpright && room.appliedExtraScaleMul &&
            close(room.extraScaleMul, 3), "room override changed");
    const auto sc2 = computeAutoFit(s, "SC2Artanis.usdz", 1);
    requireFinite(sc2);
    require(sc2.skippedPca && !sc2.appliedUpright && sc2.appliedExtraRot && sc2.appliedAxisScale &&
            sc2.axisScale == math::vec3(1, 10, 1), "SC2 override changed");
    const auto drone = computeAutoFit(s, "Drone01.glb", 1);
    requireFinite(drone);
    require(!drone.skippedPca && drone.appliedExtraScaleMul && close(drone.extraScaleMul, 0.5f),
            "drone override changed");
}
}

int main() {
    try {
        instanceEquivalence(); dominantInstances(); invalidAndOverrides();
        std::cout << "asset auto fit: expanded instances, PCA, overrides, nine checked errors and compatibility passed\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
