// demo/procedural_tree/main.cpp — showcase for Procedural Fractal Tree Generation.
//
// This demo showcases the new makeTree() procedural mesh generation.
// It generates a complex 3D L-System tree geometry purely on the CPU,
// which is then uploaded as a single mesh and drawn.
// This is perfect for generating procedural forests.

#include <cmath>
#include <cstdio>
#include <array>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/scene/MeshLodSelection.h"

using namespace mgfx;

int main() try {
    vk::Context::CreateInfo contextInfo{};
    contextInfo.title = "mGFX — Procedural Tree Demo";
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    vk::Context ctx(contextInfo);
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif
    Engine engine(ctx, swap, loop, cfg);

    // Both variants are generated once, retained across frames and have real
    // different index counts. The same selected mesh serves all draw routes,
    // including shadow/reflection; these distance thresholds are not error bounds.
    const auto fineTree = std::make_shared<vk::Mesh>(
        vk::Mesh::makeTree(engine.context(), 8.0f, 0.4f, 5));
    const auto coarseTree = std::make_shared<vk::Mesh>(
        vk::Mesh::makeTree(engine.context(), 8.0f, 0.4f, 3));
    const auto treeBounds = math::mergeBoundingSpheres(fineTree->bounds(), coarseTree->bounds());
    const std::array<float, 1> transitions{10.0f};
    const scene::MeshLodPolicy lodPolicy{transitions, 0.10f};
    if (!scene::validMeshLodPolicy(lodPolicy)) throw std::logic_error("invalid tree LOD policy");
    std::printf("Tree geometry: fine %u triangles, coarse %u triangles\n",
                fineTree->indexCount() / 3u, coarseTree->indexCount() / 3u);
    struct AcceptedTreeLods { std::optional<std::array<std::size_t, 6>> levels; };
    const auto lodState = std::make_shared<AcceptedTreeLods>();
    
    // Create wood material
    pbr::Material mtlWood{};
    mtlWood.baseColorFactor = math::vec4(0.4f, 0.25f, 0.15f, 1.0f);
    mtlWood.metallic = 0.0f;
    mtlWood.roughness = 0.85f;
    MaterialHandle hWood = engine.materials()->createMaterial(mtlWood);
    
    // Create ground plane
    vk::Mesh plane = vk::Mesh::makePlane(engine.context(), 50.0f, 1);
    pbr::Material mtlGround{};
    mtlGround.baseColorFactor = math::vec4(0.15f, 0.3f, 0.1f, 1.0f);
    mtlGround.metallic = 0.0f;
    mtlGround.roughness = 0.9f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.6f, 0.7f, 0.9f);
    atmo.zenithTint = math::vec3(0.2f, 0.4f, 0.8f);
    atmo.worldRadiance = 1.0f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = glm::normalize(math::vec3(1.0f, -0.8f, 1.0f));
    reg.slots[0].color = math::vec3(1.0f, 0.9f, 0.8f);
    reg.slots[0].radiance = 3.0f;
    engine.setLights(reg);

    double t = 0.0;
    try {
        while (!ctx.shouldClose()) {
            ctx.pollEvents();
            t += 1.0 / 60.0;

            float camX = std::sin(t * 0.3f) * 20.0f;
            float camZ = std::cos(t * 0.3f) * 20.0f;

            Camera cam{
                .eye = math::vec3(camX, 5.0f, camZ),
                .target = math::vec3(0.0f, 4.0f, 0.0f),
                .fovYRad = math::radians(60.0f),
            };

            engine.runFrame(cam, [&](Drawable& draw) {
                // Draw ground
                draw.draw(plane, hGround, math::mat4(1.0f));
            
                std::array<std::size_t, 6> candidates{};
                std::uint64_t submittedTriangles = 0;
                for (std::size_t i = 0; i < candidates.size(); ++i) {
                    math::mat4 model(1.0f);
                    if (i != 0) {
                        const auto ringIndex = static_cast<float>(i - 1u);
                        const float angle = (ringIndex / 5.0f) * 2.0f * 3.14159265f;
                        const math::vec3 pos(std::cos(angle) * 10.0f, 0.0f, std::sin(angle) * 10.0f);
                        model = glm::scale(glm::translate(model, pos), math::vec3(0.6f + ringIndex * 0.1f));
                    }
                    const auto previous = lodState->levels
                        ? std::optional<std::size_t>{(*lodState->levels)[i]} : std::nullopt;
                    candidates[i] = scene::selectMeshLod(
                        lodPolicy, math::transformBoundingSphere(treeBounds, model), draw.frameViews(), previous);
                    const auto& mesh = candidates[i] == 0 ? fineTree : coarseTree;
                    if (!draw.tryDrawMesh(mesh, hWood, model))
                        throw std::runtime_error("tree LOD mesh admission failed");
                    submittedTriangles += mesh->indexCount() / 3u;
                }
                // Callback capacity is bounded. Reject the recording if it cannot
                // preserve the accepted-selection contract; captured state outlives it.
                if (!engine.frameLoop().enqueueSubmitCommit(
                        [lodState, candidates](bool accepted) noexcept {
                            if (accepted) lodState->levels = candidates;
                        }))
                    throw std::runtime_error("tree LOD submit callback capacity exhausted");
                char label[256];
                std::snprintf(label, sizeof(label),
                    "Procedural trees: fine %u / coarse %u triangles\n"
                    "Candidate levels %zu %zu %zu %zu %zu %zu; total %llu triangles",
                    fineTree->indexCount() / 3u, coarseTree->indexCount() / 3u,
                    candidates[0], candidates[1], candidates[2], candidates[3], candidates[4], candidates[5],
                    static_cast<unsigned long long>(submittedTriangles));
                draw.drawText(label, math::vec2(20.0f, 20.0f), 24.0f);
            });
        }
    } catch (...) {
        // The ground mesh is borrowed by queued draws; retire accepted work
        // before it leaves scope on callback, capacity or recording failure.
        engine.waitIdle();
        throw;
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx procedural_tree demo] fatal: %s\n", e.what());
    return 1;
}
