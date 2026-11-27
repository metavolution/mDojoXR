// demo/hologram_showcase/main.cpp — Phase 37.0 Screen Space Hologram Showcase

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <chrono>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — Hologram Showcase",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg;
    cfg.validateShaderContract = false;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif

    // Enable the Hologram effect
    cfg.quality.hologramEnabled = true;
    cfg.postProcess.hologramStrength = 0.8f;
    cfg.postProcess.hologramScanlineDensity = 400.0f;
    cfg.postProcess.hologramScanlineSpeed = 3.0f;
    cfg.postProcess.hologramFlicker = 0.2f;

    // Enable some blooming for that glowing hologram look
    cfg.quality.bloomEnabled = true;
    // cfg.postProcess.bloomStrength = 0.05f;

    // Optional: Vignette makes it look like we're looking through a lens
    cfg.quality.vignetteEnabled = true;

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh mesh = vk::Mesh::makeCube(engine.context());

    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.01f, 0.05f, 0.1f);
    atmo.zenithTint    = math::vec3(0.0f, 0.01f, 0.05f);
    atmo.worldRadiance = 0.1f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind     = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3( 1.0f, -1.0f, -1.0f);
    reg.slots[0].color    = math::vec3(0.2f, 0.8f, 1.0f);
    reg.slots[0].radiance = 5.0f;
    engine.setLights(reg);

    pbr::Material mtl{};
    mtl.baseColorFactor = math::vec4(0.5f, 0.9f, 1.0f, 1.0f);
    mtl.metallic        = 0.5f;
    mtl.roughness       = 0.2f;
    mtl.emissiveFactor  = math::vec3(0.1f, 0.4f, 0.5f);
    const MaterialHandle h = engine.materials()->createMaterial(mtl);

    Camera cam{
        .eye      = math::vec3(0.0f, 1.5f, 3.5f),
        .target   = math::vec3(0.0f),
        .fovYRad  = math::radians(45.0f),
    };

    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        
        // Dynamically pulse the hologram to make it feel alive
        static auto t0 = std::chrono::high_resolution_clock::now();
        float time = std::chrono::duration<float>(std::chrono::high_resolution_clock::now() - t0).count();
        auto post = engine.postProcessSettings();
        post.hologramFlicker = 0.15f + 0.1f * std::sin(time * 5.0f);
        engine.setPostProcessSettings(post);
        
        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 model = glm::rotate(math::mat4(1.0f), time * 0.5f, math::vec3(0.0f, 1.0f, 0.0f));
            model = glm::rotate(model, time * 0.25f, math::vec3(1.0f, 0.0f, 0.0f));
            draw.draw(mesh, h, model);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx hologram demo] fatal: %s\n", e.what());
    return 1;
}
