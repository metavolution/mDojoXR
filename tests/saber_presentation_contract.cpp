// Retained drawable geometry, not rotated source-AABB corners, must fit the
// imported hilt to the canonical grip/emitter segment on Desktop and Quest.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "assets/DojoSaberPresentationPrep.h"
#include "assets/DojoAssetCpuLoad.h"
#include "assets/ScenePreparation.h"
#include "render/DojoSceneLayout.h"

namespace {

bool require(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

mgfx::scene::Scene sourceHandle() {
    using namespace mgfx;
    scene::Scene scene;
    scene::MeshData mesh;
    for (const auto p : {math::vec3(0.02f, 0.0f, 0.5f),
                         math::vec3(-0.02f, 0.0f, -0.5f),
                         math::vec3(0.0f, 0.03f, -0.5f),
                         math::vec3(1000.0f)}) {
        scene::Vertex v{};
        v.position = p;
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2}; // Last vertex is deliberately unreferenced.
    scene.meshes.push_back(mesh);
    for (const char* name : {"Handle", "BrilhoAzul", "BrilhoBranco"}) {
        scene::MaterialDef material;
        material.name = name;
        scene.materials.push_back(material);
    }
    for (int i = 0; i < 6; ++i) {
        scene::SceneObject object;
        object.mesh = 0;
        object.material = i < 4 ? 0 : i - 3;
        object.transform = glm::translate(math::mat4(1), math::vec3(3, 4, -2)) *
                           glm::inverse(mdojo::dojoSaberModelToGripRotation());
        scene.objects.push_back(object);
    }
    return scene;
}

} // namespace

int main() {
    using mdojo::DojoSaberHandleBounds;
    using mdojo::dojoSaberHandleFitFromBounds;
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float largest = std::numeric_limits<float>::max();
    const DojoSaberHandleBounds normal{{-0.1f, -0.1f, -0.5f}, {0.1f, 0.1f, 0.5f}};
    bool ok = require(dojoSaberHandleFitFromBounds(normal).has_value(),
                      "ordinary finite bounds must produce a fit");
    auto badBounds = normal;
    badBounds.min.x = 1.0f;
    ok &= require(!dojoSaberHandleFitFromBounds(badBounds), "reversed bounds must be rejected");
    badBounds = normal;
    badBounds.max.z = badBounds.min.z;
    ok &= require(!dojoSaberHandleFitFromBounds(badBounds), "zero axial extent must be rejected");
    for (const float value : {nan, inf, -inf}) {
        badBounds = normal;
        badBounds.min.y = value;
        ok &= require(!dojoSaberHandleFitFromBounds(badBounds), "nonfinite bounds must be rejected");
    }
    badBounds = {{largest, 0.0f, 0.0f}, {largest, 0.0f, 2.0e-6f}};
    ok &= require(!dojoSaberHandleFitFromBounds(badBounds), "overflowing fit must be rejected");
    badBounds = {{0.0f, 0.0f, 100000.0f}, {0.0f, 0.0f, 100001.0f}};
    ok &= require(!dojoSaberHandleFitFromBounds(badBounds),
                  "precision-losing finite fit must be rejected");

    const auto source = sourceHandle();
    const auto prepare = [](const auto& scene) {
        return mdojo::prepareDojoSaberPresentationScene(
            scene, "assets/gltf/obi_wans_light_saber.glb");
    };
    const auto result = prepare(source);
    ok &= require(result.report.status == mdojo::DojoSaberPresentationPrepStatus::Applied &&
                      result.derived && result.report.handleBounds,
                      "reviewed static handle must publish geometry-derived axial bounds");
    if (!ok) return 1;
    ok &= require(source.objects.size() == 6 && result.derived->objects.size() == 4,
                  "preparation must strip only source blade layers and leave source unchanged");
    const auto& bounds = *result.report.handleBounds;
    ok &= require(std::abs(bounds.max.z - bounds.min.z - 1.0f) < 1.0e-4f,
                  "unreferenced geometry must not authorize hilt scale");

    mdojo::LoadedAsset handle;
    handle.valid = true;
    handle.saberPresentation = result.report;
    const auto fit = mdojo::dojoSaberHandleFit(handle);
    const auto fromGripAxis = glm::inverse(mdojo::dojoSaberModelToGripRotation());
    const float x = 0.5f * (bounds.min.x + bounds.max.x);
    const float y = 0.5f * (bounds.min.y + bounds.max.y);
    const auto pommel = fit * fromGripAxis * glm::vec4(x, y, bounds.max.z, 1);
    const auto emitter = fit * fromGripAxis * glm::vec4(x, y, bounds.min.z, 1);
    ok &= require(glm::length(glm::vec3(pommel)) < 1.0e-4f &&
                  glm::length(glm::vec3(emitter) - glm::vec3(
                      0, 0, -mdojo::SaberController::kEmitterOffsetFromGrip)) < 1.0e-4f,
                  "fitted hilt must span grip zero to the canonical emitter without an air gap");

    auto invalid = source;
    invalid.meshes[0].indices[0] = 99;
    ok &= require(prepare(invalid).report.status == mdojo::DojoSaberPresentationPrepStatus::Rejected,
                  "invalid referenced indices must reject the candidate");
    invalid = source;
    invalid.meshes[0].vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();
    ok &= require(prepare(invalid).report.status == mdojo::DojoSaberPresentationPrepStatus::Rejected,
                  "nonfinite referenced geometry must reject the candidate");
    invalid = source;
    invalid.objects[0].instanceTransforms.push_back(glm::mat4(1));
    ok &= require(prepare(invalid).report.status == mdojo::DojoSaberPresentationPrepStatus::Rejected,
                  "changed instanced topology must not publish a static fit");
    invalid = source;
    invalid.meshes[0].vertices[3].position.x = nan;
    ok &= require(prepare(invalid).report.status == mdojo::DojoSaberPresentationPrepStatus::Applied,
                  "unreferenced invalid vertex must not authorize or reject the fit");
    invalid = source;
    invalid.objects[0].transform[0][3] = 1.0f;
    const auto projective = prepare(invalid);
    ok &= require(projective.report.status == mdojo::DojoSaberPresentationPrepStatus::Rejected &&
                      !projective.derived,
                  "projective referenced geometry must reject without publishing a candidate");
    invalid = source;
    invalid.objects[0].transform[3][0] = inf;
    const auto nonfinite = prepare(invalid);
    ok &= require(nonfinite.report.status == mdojo::DojoSaberPresentationPrepStatus::Rejected &&
                      !nonfinite.derived,
                  "nonfinite transformed geometry must reject without publishing a candidate");
    invalid = source;
    for (auto& object : invalid.objects) object.transform[3][2] += 100000.0f;
    const auto imprecise = prepare(invalid);
    ok &= require(imprecise.report.status == mdojo::DojoSaberPresentationPrepStatus::Rejected &&
                      !imprecise.derived,
                  "precision-losing transformed handle must not publish a candidate");
    ok &= require(mdojo::prepareDojoSaberPresentationScene(source, "custom.glb").report.status ==
                      mdojo::DojoSaberPresentationPrepStatus::NotApplicable,
                  "custom assets must retain their existing preparation policy");

    constexpr auto assetPath = "assets/gltf/obi_wans_light_saber.glb";
    mgfx::scene::UniversalAssetLoader loader;
    mdojo::registerDojoGltfLoader(loader);
    auto loaded = mdojo::loadGltfAssetCpu(loader, assetPath);
    mdojo::EmbeddedSceneSourcesGuard cleanup(loaded.outcome.scene);
    const bool loadedAsset = loaded.outcome.success &&
        mdojo::assetReadinessRenderable(loaded.readiness);
    ok &= require(loadedAsset, "bundled saber GLB must load as renderable CPU content");
    if (loadedAsset) {
        const auto bundled = mdojo::prepareDojoSaberPresentationScene(loaded.outcome.scene, assetPath);
        const bool admitted = bundled.report.status == mdojo::DojoSaberPresentationPrepStatus::Applied &&
                              bundled.derived && bundled.report.handleBounds;
        ok &= require(admitted, "bundled saber handle must pass drawable fit admission");
        if (admitted) {
            const auto matrix = dojoSaberHandleFitFromBounds(*bundled.report.handleBounds);
            ok &= require(matrix.has_value(), "bundled saber must retain a valid shared fit");
            if (matrix) {
                float minZ = std::numeric_limits<float>::max();
                float maxZ = -std::numeric_limits<float>::max();
                bool finite = true;
                for (const auto& object : bundled.derived->objects) {
                    const auto& mesh = bundled.derived->meshes.at(object.mesh);
                    for (const auto index : mesh.indices) {
                        const auto p = *matrix * object.transform * mgfx::math::vec4(mesh.vertices.at(index).position, 1.0f);
                        finite &= std::isfinite(p.x) && std::isfinite(p.y) &&
                                  std::isfinite(p.z) && std::isfinite(p.w) &&
                                  std::abs(p.w - 1.0f) <= 1.0e-5f;
                        minZ = std::min(minZ, p.z);
                        maxZ = std::max(maxZ, p.z);
                    }
                }
                ok &= require(finite && std::abs(maxZ) <= 1.0e-4f &&
                                  std::abs(minZ + mdojo::SaberGeometry::kEmitterOffsetFromGrip) <= 1.0e-4f,
                              "bundled drawable extrema must fit the canonical grip and emitter");
            }
        }
        auto changedTopology = loaded.outcome.scene;
        // Removing one reviewed object is independent of the GLB's object/material ordering.
        changedTopology.objects.pop_back();
        const auto rejected = mdojo::prepareDojoSaberPresentationScene(changedTopology, assetPath);
        ok &= require(rejected.report.status == mdojo::DojoSaberPresentationPrepStatus::Rejected &&
                          !rejected.derived,
                      "changed bundled topology must reject without a derived handle");
    }
    if (!ok) return 1;
    std::puts("saber presentation contract ok");
}
