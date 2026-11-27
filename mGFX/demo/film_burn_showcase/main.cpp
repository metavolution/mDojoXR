// demo/film_burn_showcase/main.cpp
// Demonstrates Phase 54.0 - Cinematic Film Burn Effect

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Cinematic Film Burn Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::ultra(); 
    
    // Enable the effect
    cfg.quality.filmBurnEnabled = true;
    cfg.postProcess.filmBurnStrength = 1.0f;
    cfg.postProcess.filmBurnSpeed = 1.0f;
    
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(), 64, 64);
    vk::Mesh cube = vk::Mesh::makeCube(engine.context());

    pbr::Material mtlGround{};
    mtlGround.baseColorFactor = math::vec4(0.1f, 0.1f, 0.1f, 1.0f);
    mtlGround.roughness = 0.9f;
    mtlGround.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlGold{};
    mtlGold.baseColorFactor = math::vec4(1.0f, 0.8f, 0.3f, 1.0f);
    mtlGold.roughness = 0.2f;
    mtlGold.metallic = 1.0f;
    MaterialHandle hGold = engine.materials()->createMaterial(mtlGold);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.1f, 0.0f, 0.2f);
    atmo.zenithTint = math::vec3(0.01f, 0.0f, 0.05f);
    atmo.worldRadiance = 0.05f;
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(1.0f, -0.5f, 1.0f));
    sun.color = math::vec3(1.0f, 0.9f, 0.8f);
    sun.radiance = 8.0f;
    sun.castsShadow = true;
    reg.slots[0] = sun;
    reg.activeCount = 1;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        float pulse = 0.8f + 0.5f * sin(t * 1.5f) * cos(t * 0.8f);
        auto post = engine.postProcessSettings();
        post.filmBurnStrength = pulse;
        engine.setPostProcessSettings(post);

        Camera cam{
            .eye = math::vec3(0.0f, 1.5f, -6.0f),
            .target = math::vec3(0.0f, 0.5f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, -1.0f, 0.0f)), math::vec3(10.0f, 0.5f, 10.0f));
            draw.draw(cube, hGround, floor);

            math::vec3 centerPos(0.0f, 0.5f + 0.2f * std::sin(t * 2.0f), 0.0f);
            math::mat4 centerCore = glm::scale(glm::translate(math::mat4(1.0f), centerPos), math::vec3(1.0f));
            centerCore = glm::rotate(centerCore, (float)t, math::vec3(0.0f, 1.0f, 0.0f));
            draw.draw(sphere, hGold, centerCore);

            char msg[128];
            snprintf(msg, sizeof(msg), "Cinematic Film Burn\nStrength: %.2f", engine.postProcessSettings().filmBurnStrength);
            draw.drawText(msg, math::vec2(20.0f, 20.0f), 28.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx film burn showcase demo] fatal: %s\n", e.what());
    return 1;
}
