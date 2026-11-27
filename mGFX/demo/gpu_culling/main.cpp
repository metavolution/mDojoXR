// demo/gpu_culling/main.cpp — showcase for the GPU-driven Culling feature.
//
// This demo spawns a massive grid of 125,000 cubes. 
// Without GPU-driven culling, dispatching this many draw calls could bottleneck the CPU/GPU.
// The engine automatically records all items and processes their frustum intersections on the GPU,
// dispatching only the visible meshes through indirect draws.

#include <cmath>
#include <cstdio>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — GPU Culling Demo"
    });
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

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    
    pbr::Material mtl{};
    mtl.baseColorFactor = math::vec4(0.8f, 0.3f, 0.3f, 1.0f);
    mtl.metallic = 0.1f;
    mtl.roughness = 0.5f;
    MaterialHandle hMtl = engine.materials()->createMaterial(mtl);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.4f, 0.6f, 0.8f);
    atmo.zenithTint = math::vec3(0.1f, 0.3f, 0.6f);
    atmo.worldRadiance = 1.0f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(1.0f, -1.0f, 1.0f);
    reg.slots[0].color = math::vec3(1.0f, 0.95f, 0.9f);
    reg.slots[0].radiance = 3.0f;
    engine.setLights(reg);

    // Create a 50x50x50 grid of cubes = 125,000 cubes
    // GPU culling will handle the vast majority that fall outside the view frustum.
    std::vector<math::mat4> transforms;
    transforms.reserve(125000);
    for (int x = -25; x < 25; ++x) {
        for (int y = -25; y < 25; ++y) {
            for (int z = -25; z < 25; ++z) {
                math::mat4 M = glm::translate(math::mat4(1.0f), math::vec3(x * 2.5f, y * 2.5f, z * 2.5f));
                M = glm::scale(M, math::vec3(0.5f));
                transforms.push_back(M);
            }
        }
    }

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        // Orbit camera around the massive grid
        float camX = std::sin(t * 0.2f) * 150.0f;
        float camZ = std::cos(t * 0.2f) * 150.0f;

        Camera cam{
            .eye = math::vec3(camX, 30.0f, camZ),
            .target = math::vec3(0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            for (const auto& M : transforms) {
                draw.draw(cube, hMtl, M);
            }

            draw.drawText("GPU-Driven Frustum Culling Active\nRendering 125,000 meshes\nMost are culled via compute shader", math::vec2(20.0f, 20.0f), 24.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx gpu_culling demo] fatal: %s\n", e.what());
    return 1;
}
