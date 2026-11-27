#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

#include "assets/DojoAssetCpuLoad.h"
#include "assets/DojoAssetPlacement.h"
#include "support/asset_bounds_checks.h"

namespace {
using mgfx::math::mat4;
using mgfx::math::vec3;
using mgfx::math::vec4;
using mgfx::scene::Scene;

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

Scene triangle(const vec3& first = {0, 0, 0}, const vec3& second = {2, 0, 0},
               const vec3& third = {0, 1, 0}) {
    Scene scene;
    auto& mesh = scene.meshes.emplace_back();
    mesh.vertices.resize(3);
    mesh.vertices[0].position = first;
    mesh.vertices[1].position = second;
    mesh.vertices[2].position = third;
    mesh.indices = {0, 1, 2};
    scene.materials.emplace_back();
    auto& object = scene.objects.emplace_back();
    object.mesh = object.material = 0;
    return scene;
}

bool checkInstanceComposition() {
    auto scene = triangle();
    auto& object = scene.objects[0];
    // Exact quarter-turn + translation: (x,y,z) -> (10-y,20+x,z-5).
    // No trigonometric approximation or copy of the bounds accumulator.
    object.transform = mat4(vec4(0, 1, 0, 0), vec4(-1, 0, 0, 0),
                            vec4(0, 0, 1, 0), vec4(10, 20, -5, 1));
    object.instanceTransforms = {
        mat4(vec4(3, 0, 0, 0), vec4(0, 2, 0, 0),
             vec4(0, 0, 1, 0), vec4(4, -2, 7, 1)),
        mat4(vec4(1, 0, 0, 0), vec4(0, 1, 0, 0),
             vec4(0, 0, 1, 0), vec4(-5, 3, -4, 1))};
    // Hand-composed vertices: (12,24,2),(12,30,2),(10,24,2),
    //                         (7,15,-9),(7,17,-9),(6,15,-9).
    const auto summary = mdojo::summarizeCpuScene("instances", scene);
    if (!summary.hasBounds || summary.aabbMin != vec3(6, 15, -9) ||
        summary.aabbMax != vec3(12, 30, 2) || summary.triangleCount != 1 ||
        summary.meshCount != 1 || summary.objectCount != 1) {
        return fail("non-commuting instance/group composition or source inventory changed");
    }
    std::reverse(object.instanceTransforms.begin(), object.instanceTransforms.end());
    const auto reversed = mdojo::summarizeCpuScene("instances", scene);
    if (reversed.aabbMin != summary.aabbMin || reversed.aabbMax != summary.aabbMax) {
        return fail("authored instance order changed indexed bounds");
    }
    object.instanceTransforms.erase(object.instanceTransforms.begin());
    const auto single = mdojo::summarizeCpuScene("instances", scene);
    if (single.aabbMin != vec3(10, 24, 2) || single.aabbMax != vec3(12, 30, 2)) {
        return fail("authored instances retained a phantom uninstanced draw");
    }
    return true;
}

bool checkReadinessAndInvalidPrefix() {
    for (int failureKind = 0; failureKind < 3; ++failureKind) {
        auto scene = triangle();
        scene.meshes.push_back(scene.meshes[0]);
        auto& secondObject = scene.objects.emplace_back();
        secondObject.mesh = 1;
        secondObject.material = 0;
        // Reject AFTER the first complete object's valid evidence.
        if (failureKind == 0) scene.meshes[1].indices[2] = 3;
        if (failureKind == 1) {
            scene.meshes[1].vertices[2].position.x = std::numeric_limits<float>::quiet_NaN();
        }
        if (failureKind == 2) {
            auto& object = scene.objects[1];
            object.instanceTransforms = {mat4(1), mat4(1)};
            object.instanceTransforms[1][3].y = std::numeric_limits<float>::infinity();
        }
        mdojo::CpuAssetLoadResult loaded;
        loaded.summary = mdojo::summarizeCpuScene("invalid-prefix", scene);
        loaded.readiness = mdojo::classifyCpuAssetReadiness(true, true, loaded.summary);
        const auto admission = mdojo::planCpuAssetAdoption(loaded);
        const auto placement = mdojo::planAssetOnFloor(loaded.summary, {3, 0, -2}, 4, 1.25f);
        if (loaded.summary.hasBounds || loaded.summary.aabbMin != vec3(0) ||
            loaded.summary.aabbMax != vec3(0) || loaded.summary.triangleCount != 2 ||
            loaded.summary.meshCount != 2 || loaded.summary.objectCount != 2 ||
            admission.readiness != mdojo::AssetReadiness::NonRenderable ||
            !admission.hasCpuScene || admission.shouldAdopt || placement.usedBounds ||
            vec3(placement.model * vec4(0, 0, 0, 1)) != vec3(3, 1.25f, -2)) {
            return fail("valid prefix or rejected geometry authorized placement/adoption");
        }
    }
    const auto scene = triangle();
    mdojo::CpuAssetLoadResult valid;
    valid.summary = mdojo::summarizeCpuScene("valid", scene);
    valid.readiness = mdojo::classifyCpuAssetReadiness(true, true, valid.summary);
    if (!mdojo::planCpuAssetAdoption(valid).shouldAdopt) {
        return fail("valid referenced geometry lost adoption eligibility");
    }
    return true;
}

bool checkDrawableMaterialAdmission() {
    constexpr vec3 target{3, 0, -2};
    constexpr float floor = 1.25f;
    for (const int material : {-2, -1, 1}) {
        auto scene = triangle();
        scene.objects[0].material = material;
        scene.textures.emplace_back();
        mdojo::CpuAssetLoadResult loaded;
        loaded.summary = mdojo::summarizeCpuScene("invalid-material", scene);
        loaded.readiness = mdojo::classifyCpuAssetReadiness(true, true, loaded.summary);
        const auto admission = mdojo::planCpuAssetAdoption(loaded);
        const auto placement = mdojo::planAssetOnFloor(loaded.summary, target, 4, floor);
        if (loaded.summary.hasBounds || loaded.summary.aabbMin != vec3(0) ||
            loaded.summary.aabbMax != vec3(0) || loaded.summary.objectCount != 1 ||
            loaded.summary.meshCount != 1 || loaded.summary.materialCount != 1 ||
            loaded.summary.textureCount != 1 || loaded.summary.triangleCount != 1 ||
            admission.readiness != mdojo::AssetReadiness::NonRenderable ||
            !admission.hasCpuScene || admission.shouldAdopt || placement.usedBounds ||
            vec3(placement.model * vec4(0, 0, 0, 1)) != vec3(3, floor, -2)) {
            return fail("invalid material authorized bounds or changed source inventory");
        }
    }

    auto scene = triangle();
    scene.textures.emplace_back();
    for (const int material : {-1, 1}) {
        auto distant = scene.meshes[0];
        for (auto& vertex : distant.vertices) vertex.position += vec3(10000);
        scene.meshes.push_back(std::move(distant));
        auto& object = scene.objects.emplace_back();
        object.mesh = static_cast<mgfx::scene::MeshIndex>(scene.meshes.size() - 1);
        object.material = material;
    }
    mdojo::CpuAssetLoadResult loaded;
    loaded.summary = mdojo::summarizeCpuScene("mixed-materials", scene);
    loaded.readiness = mdojo::classifyCpuAssetReadiness(true, true, loaded.summary);
    const auto admission = mdojo::planCpuAssetAdoption(loaded);
    const auto placement = mdojo::planAssetOnFloor(loaded.summary, target, 4, floor);
    if (!loaded.summary.hasBounds || loaded.summary.aabbMin != vec3(0) ||
        loaded.summary.aabbMax != vec3(2, 1, 0) || loaded.summary.objectCount != 3 ||
        loaded.summary.meshCount != 3 || loaded.summary.materialCount != 1 ||
        loaded.summary.textureCount != 1 || loaded.summary.triangleCount != 3 ||
        admission.readiness != mdojo::AssetReadiness::Renderable || !admission.shouldAdopt ||
        !placement.usedBounds || placement.assetCentre != vec3(1, 0.5f, 0) ||
        placement.assetHalfExtent != vec3(1, 0.5f, 0) || placement.uniformScale != 4 ||
        vec3(placement.model * vec4(0, 0, 0, 1)) != vec3(-1, floor, -2) ||
        vec3(placement.model * vec4(2, 1, 0, 1)) != vec3(7, 5.25f, -2)) {
        return fail("nondrawable material affected mixed-scene placement or inventory");
    }
    return true;
}

bool checkPlacementAgainstDoubleOracle() {
    const float largest = std::numeric_limits<float>::max();
    struct Bounds { vec3 lo; vec3 hi; };
    const std::array cases{
        Bounds{{1, 2, 3}, {3, 6, 4}},
        Bounds{vec3(2.0e38f), vec3(2.5e38f)},
        Bounds{vec3(-2.5e38f), vec3(-2.0e38f)},
        Bounds{vec3(-largest), vec3(largest)},
        Bounds{{-largest, 1.0e38f, -2.0e38f}, {1.0e38f, largest, 2.5e38f}}};
    constexpr vec3 target{3, 0, -2};
    constexpr float floor = 1.25f;
    constexpr float targetHalfExtent = 4;
    for (const auto& bounds : cases) {
        // Actual indexed triangles supply the evidence, rather than a hand-set
        // hasBounds flag that bypasses the source admission seam.
        const auto scene = triangle(bounds.lo, {bounds.hi.x, bounds.hi.y, bounds.lo.z},
                                    {bounds.lo.x, bounds.lo.y, bounds.hi.z});
        const auto summary = mdojo::summarizeCpuScene("placement", scene);
        const auto plan = mdojo::planAssetOnFloor(summary, target, targetHalfExtent, floor);
        if (!summary.hasBounds || !plan.usedBounds || !std::isfinite(plan.uniformScale)) {
            return fail("finite indexed source did not produce a bounded placement plan");
        }
        for (int axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(plan.assetCentre[axis]) ||
                !std::isfinite(plan.assetHalfExtent[axis])) {
                return fail("finite endpoints overflowed centre/half-extent");
            }
        }
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                if (!std::isfinite(plan.model[column][row])) {
                    return fail("finite bounds produced an invalid placement matrix");
                }
            }
        }
        // Wider arithmetic oracle: source-relative coordinates expressed in
        // the target frame. It does not reproduce GLM matrix construction.
        const glm::dvec3 lo(bounds.lo), hi(bounds.hi);
        const auto centre = lo + (hi - lo) / 2.0;
        const auto half = (hi - lo) / 2.0;
        const double scale = targetHalfExtent / std::max({half.x, half.y, half.z});
        if (std::fabs(static_cast<double>(plan.uniformScale) / scale - 1.0) > 3.0e-6) {
            return fail("uniform placement scale differs from independent double oracle");
        }
        for (unsigned mask = 0; mask < 8; ++mask) {
            const vec3 corner{(mask & 1) ? bounds.hi.x : bounds.lo.x,
                              (mask & 2) ? bounds.hi.y : bounds.lo.y,
                              (mask & 4) ? bounds.hi.z : bounds.lo.z};
            const auto actual = plan.model * vec4(corner, 1);
            const glm::dvec3 point(corner);
            const glm::dvec3 expected{
                target.x + (point.x - centre.x) * scale,
                floor + (point.y - lo.y) * scale,
                target.z + (point.z - centre.z) * scale};
            for (int axis = 0; axis < 3; ++axis) {
                if (!std::isfinite(actual[axis]) ||
                    std::fabs(static_cast<double>(actual[axis]) - expected[axis]) > 2.0e-4) {
                    return fail("placed AABB corner differs from independent double oracle");
                }
            }
        }
    }
    return true;
}
} // namespace

int main() {
    if (!asset_bounds_checks::checkDrawableGeometryBounds(fail)) return 1;
    if (!checkInstanceComposition()) return 1;
    if (!checkReadinessAndInvalidPrefix()) return 1;
    if (!checkDrawableMaterialAdmission()) return 1;
    if (!checkPlacementAgainstDoubleOracle()) return 1;
    std::puts("asset bounds contract ok");
}
