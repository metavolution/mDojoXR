// demo/texture_loader_demo/main.cpp — demonstrates TextureLoader and MaterialPresets
#include <cmath>
#include <cstdio>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"
#include "mgfx/TextureLoader.h"
#include "mgfx/pbr/MaterialPresets.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title                   = "mGFX — texture loader demo",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, Engine::Config{
        .validateShaderContract  = true,
#ifdef MGFX_DEMO_SHADER_DIR
        .shaderSourceDir         = MGFX_DEMO_SHADER_DIR,
#endif
    });

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());

    // Use a canonical preset
    pbr::Material mtl = pbr::preset::mattePaint();
    mtl.metallic = 1.0f; // Make it metallic so environment reflects
    mtl.roughness = 0.2f;

    // Load an albedo texture
    auto albedo = TextureLoader::load2D(engine.context(), MGFX_DEMO_ASSET_DIR "textures/floor-crystalmetal-01.png", true);

    const MaterialHandle h = engine.materials()->createMaterial(mtl, albedo.get(), nullptr, nullptr, nullptr, nullptr);

    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.95f, 0.55f, 0.30f);
    atmo.zenithTint    = math::vec3(0.10f, 0.20f, 0.55f);
    atmo.worldRadiance = 0.7f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind     = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(0.4f, -1.0f, -0.4f);
    reg.slots[0].color    = math::vec3(1.0f, 0.96f, 0.88f);
    reg.slots[0].radiance = 4.0f;
    engine.setLights(reg);

    Camera cam{
        .eye      = math::vec3(0.0f, 1.5f, 4.5f),
        .target   = math::vec3(0.0f),
        .fovYRad  = math::radians(50.0f),
    };

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0; 

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 M = math::mat4(1.0f);
            M = glm::rotate(M, float(t) * 0.7f, math::vec3(0, 1, 0));
            M = glm::rotate(M, float(t) * 0.3f, math::vec3(1, 0, 0));
            draw.draw(cube, h, M);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx texture_loader_demo] fatal: %s\n", e.what());
    return 1;
}
