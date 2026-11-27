#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

#include "app/GraphicsQualityPolicy.h"
#include "render/DojoDecorationGeometry.h"
#include "render/DojoDecorationLayout.h"

namespace {
using namespace mdojo;
using namespace mgfx;
int checks = 0;
void require(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
struct Bounds { math::vec3 min{std::numeric_limits<float>::infinity()}, max{-std::numeric_limits<float>::infinity()}; };
Bounds bounds(const scene::MeshData& mesh, const math::mat4& matrix) {
    Bounds out;
    for (const auto index : mesh.indices) {
        const auto p = math::vec3(matrix * math::vec4(mesh.vertices.at(index).position, 1));
        out.min = glm::min(out.min, p); out.max = glm::max(out.max, p);
    }
    return out;
}
void geometryContact(const DojoRoomEnvelope& envelope, DojoSceneProfile profile) {
    profile.maxCrystalDecorationAnchors = 0;
    const auto built = buildDojoDecorationScene(envelope, profile);
    require(built.report.structuralRibInstances == built.report.structuralBracketInstances, "post/cap instance counts must match");
    const scene::SceneObject *posts = nullptr, *caps = nullptr;
    for (const auto& object : built.scene.objects) {
        const auto& semantic = object.metadata.at("mdojo:surface");
        if (semantic == "structural.rib.wood") posts = &object;
        if (semantic == "structural.bracket.bronze") caps = &object;
    }
    require(posts && caps && posts->instanceTransforms.size() == caps->instanceTransforms.size(), "both structural material batches must publish together");
    for (std::size_t i = 0; i < posts->instanceTransforms.size(); ++i) {
        const auto post = bounds(built.scene.meshes.at(posts->mesh), posts->transform * posts->instanceTransforms[i]);
        const auto cap = bounds(built.scene.meshes.at(caps->mesh), caps->transform * caps->instanceTransforms[i]);
        require(std::abs(post.min.y - envelope.floorY) < 1e-5f, "post must touch floor");
        require(std::abs(cap.min.y - post.max.y) < 1e-5f, "bronze cap must touch wood post; no floating gap");
        require(std::abs((cap.min.x + cap.max.x) - (post.min.x + post.max.x)) < 1e-5f &&
                std::abs((cap.min.z + cap.max.z) - (post.min.z + post.max.z)) < 1e-5f, "cap must share its post's XZ centre");
        require(cap.min.x < post.min.x && cap.max.x > post.max.x && cap.min.z < post.min.z && cap.max.z > post.max.z,
                "capital overhang must cover the post footprint");
        require(cap.max.y < envelope.ceilingY, "freestanding capital remains below ceiling");
    }
    require(built.report.addedBatches == 2, "structure remains two instanced material batches");
}
} // namespace

int main() {
    try {
        for (const auto profile : {GraphicsProfile::Mobile, GraphicsProfile::Desktop}) {
            for (const auto detail : {GraphicsDetail::Low, GraphicsDetail::High}) {
                const auto quality = resolveGraphicsQuality(profile, detail);
                geometryContact(dojoRoomEnvelope("assets/gltf/room01-complete.glb"), quality.scene);
                geometryContact(dojoRoomEnvelope(""), quality.scene);
            }
        }
        DojoSceneProfile p;
        p.maxCrystalDecorationAnchors = 0;
        p.maxStructuralDecorationStations = 4;
        p.maxDecorationInstances = 100; p.maxDecorationTriangles = 10000; p.maxDecorationBatches = 2;
        const auto full = buildDojoDecorationScene({}, p);
        require(full.report.structuralRibInstances == 8 && full.report.structuralBracketInstances == 8, "four stations keep eight complete piers");
        for (unsigned instances = 1; instances <= 17; ++instances) {
            auto reduced = p; reduced.maxDecorationInstances = instances;
            const auto scene = buildDojoDecorationScene({}, reduced);
            require(scene.report.structuralRibInstances == scene.report.structuralBracketInstances, "instance truncation retains whole assemblies");
            require(scene.report.admittedInstances == 2 * std::min<std::size_t>(8, instances / 2), "two instances are charged per pier");
            require(scene.report.truncatedByInstanceBudget == (instances < 16), "instance truncation is reported accurately");
        }
        const auto trianglesPerPair = 2 * full.report.structuralTrianglesPerInstance;
        for (unsigned budget = 1; budget <= trianglesPerPair * 2 + 1; ++budget) {
            auto reduced = p; reduced.maxDecorationTriangles = budget;
            const auto scene = buildDojoDecorationScene({}, reduced);
            require(scene.report.structuralRibInstances == scene.report.structuralBracketInstances, "triangle truncation retains whole assemblies");
            require(scene.report.submittedTriangles == (budget / trianglesPerPair) * trianglesPerPair, "triangle charge matches complete piers");
            require(scene.report.truncatedByTriangleBudget, "small triangle budget reports truncation");
        }
        auto oneBatch = p; oneBatch.maxDecorationBatches = 1;
        const auto noStructure = buildDojoDecorationScene({}, oneBatch);
        require(noStructure.scene.objects.empty() && noStructure.report.truncatedByBatchBudget, "one batch cannot publish half an assembly");
        oneBatch.maxCrystalDecorationAnchors = 2;
        const auto crystalsOnly = buildDojoDecorationScene({}, oneBatch);
        require(crystalsOnly.report.crystalInstances > 0 && crystalsOnly.report.structuralRibInstances == 0 &&
                crystalsOnly.report.structuralBracketInstances == 0 && crystalsOnly.report.addedBatches == 1,
                "unused structural budget remains available for crystals");
        const auto dense = compileDojoDecorationLayout({}, p);
        auto low = p; low.maxStructuralDecorationStations = 2;
        const auto sparse = compileDojoDecorationLayout({}, low);
        for (std::size_t i = 0; i < sparse.woodRibTransforms.size(); ++i)
            require(sparse.woodRibTransforms[i] == dense.woodRibTransforms[i] && sparse.bronzeBracketTransforms[i] == dense.bronzeBracketTransforms[i],
                    "density caps keep the exact same assembly prefix");
        require(dense.generatorVersion == 6 && dense.generatorConfigSha256.size() == 64, "placement semantics publish a new generator identity");
        std::printf("structural_ornament_contract: %d checks passed\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "structural_ornament_contract failed after %d checks: %s\n", checks, e.what());
        return 1;
    }
}
