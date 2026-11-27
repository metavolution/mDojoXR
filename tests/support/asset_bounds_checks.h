#pragma once

#include <limits>

#include <glm/gtc/matrix_transform.hpp>

#include "assets/DojoAssetAnalysis.h"

// One fixture suite serves API integration and the isolated CPU contract.
namespace asset_bounds_checks {

inline bool checkDrawableGeometryBounds(bool (*reportFailure)(const char*)) {
    mgfx::scene::Scene scene;
    scene.materials.emplace_back();

    mgfx::scene::MeshData referencedVertexOnly;
    referencedVertexOnly.vertices.resize(1);
    referencedVertexOnly.vertices[0].position = {10.0f, 20.0f, 30.0f};
    scene.meshes.push_back(referencedVertexOnly);
    mgfx::scene::SceneObject vertexOnlyObject;
    vertexOnlyObject.mesh = 0;
    vertexOnlyObject.material = 0;
    scene.objects.push_back(vertexOnlyObject);

    mgfx::scene::MeshData unreferencedTriangle;
    unreferencedTriangle.vertices.resize(3);
    unreferencedTriangle.vertices[0].position = {-50.0f, -50.0f, -50.0f};
    unreferencedTriangle.vertices[1].position = {-40.0f, -50.0f, -50.0f};
    unreferencedTriangle.vertices[2].position = {-50.0f, -40.0f, -50.0f};
    unreferencedTriangle.indices = {0, 1, 2};
    scene.meshes.push_back(unreferencedTriangle);

    const auto noDrawable = mdojo::summarizeCpuScene("contract", scene);
    if (noDrawable.hasBounds || mdojo::isRenderableAssetSummary(noDrawable)) {
        return reportFailure("vertex-only and unreferenced geometry became renderable evidence");
    }

    mgfx::scene::MeshData drawable;
    drawable.vertices.resize(3);
    drawable.vertices[0].position = {-1.0f, -2.0f, -3.0f};
    drawable.vertices[1].position = {4.0f, 5.0f, 6.0f};
    drawable.vertices[2].position = {0.0f, 1.0f, 2.0f};
    drawable.indices = {0, 1, 2};
    scene.meshes.push_back(drawable);
    mgfx::scene::SceneObject drawableObject;
    drawableObject.mesh = 2;
    drawableObject.material = 0;
    scene.objects.push_back(drawableObject);

    const auto bounded = mdojo::summarizeCpuScene("contract", scene);
    if (!bounded.hasBounds || bounded.aabbMin.x != -1.0f || bounded.aabbMin.y != -2.0f ||
        bounded.aabbMin.z != -3.0f || bounded.aabbMax.x != 4.0f ||
        bounded.aabbMax.y != 5.0f || bounded.aabbMax.z != 6.0f) {
        return reportFailure("drawable triangle bounds included unrelated geometry or were incomplete");
    }

    auto& measured = scene.meshes[2];
    measured.vertices.emplace_back().position = {10000, 20000, 30000};
    const auto unusedExtreme = mdojo::summarizeCpuScene("contract", scene);
    measured.vertices.back().position.x = std::numeric_limits<float>::quiet_NaN();
    const auto unusedNonFinite = mdojo::summarizeCpuScene("contract", scene);
    if (!unusedExtreme.hasBounds || !unusedNonFinite.hasBounds ||
        unusedExtreme.aabbMin != bounded.aabbMin || unusedExtreme.aabbMax != bounded.aabbMax ||
        unusedNonFinite.aabbMin != bounded.aabbMin || unusedNonFinite.aabbMax != bounded.aabbMax ||
        unusedNonFinite.triangleCount != bounded.triangleCount) {
        return reportFailure("unused vertex changed indexed bounds or source inventory");
    }

    auto& instanced = scene.objects.back();
    instanced.transform = glm::translate(mgfx::math::mat4(1), {10, 2, -4});
    instanced.instanceTransforms = {
        glm::scale(mgfx::math::mat4(1), {2, 3, 1}),
        glm::translate(mgfx::math::mat4(1), {-20, 0, 0})};
    const auto instances = mdojo::summarizeCpuScene("contract", scene);
    if (!instances.hasBounds || instances.aabbMin != mgfx::math::vec3(-11, -4, -7) ||
        instances.aabbMax != mgfx::math::vec3(18, 17, 2)) {
        return reportFailure("instance bounds lost group composition or an authored instance");
    }
    instanced.instanceTransforms = {glm::translate(mgfx::math::mat4(1), {20, 0, 0})};
    const auto oneInstance = mdojo::summarizeCpuScene("contract", scene);
    if (!oneInstance.hasBounds || oneInstance.aabbMin != mgfx::math::vec3(29, 0, -7) ||
        oneInstance.aabbMax != mgfx::math::vec3(34, 7, 2)) {
        return reportFailure("instanced bounds included a phantom object-origin draw");
    }
    instanced.instanceTransforms[0][3].x = std::numeric_limits<float>::quiet_NaN();
    if (mdojo::summarizeCpuScene("contract", scene).hasBounds) {
        return reportFailure("invalid authored instance published partial bounds");
    }
    instanced.instanceTransforms.clear();
    instanced.transform = mgfx::math::mat4(1);
    measured.indices[2] = static_cast<std::uint32_t>(measured.vertices.size());
    const auto invalidIndex = mdojo::summarizeCpuScene("contract", scene);
    if (invalidIndex.hasBounds || invalidIndex.aabbMin != mgfx::math::vec3(0) ||
        invalidIndex.aabbMax != mgfx::math::vec3(0)) {
        return reportFailure("invalid referenced index published a plausible prefix AABB");
    }
    measured.indices[2] = 2;
    measured.vertices[1].position.x = std::numeric_limits<float>::quiet_NaN();
    const auto nonFinite = mdojo::summarizeCpuScene("contract", scene);
    if (nonFinite.hasBounds || mdojo::isRenderableAssetSummary(nonFinite)) {
        return reportFailure("non-finite drawable geometry published bounds");
    }
    return true;
}

} // namespace asset_bounds_checks
