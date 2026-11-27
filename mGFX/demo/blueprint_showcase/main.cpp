// demo/blueprint_showcase/main.cpp — Blueprint Stylization Showcase
//
// Demonstrates Phase 39.0 feature:
// - Screen Space Blueprint Effect

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main(int argc, char** argv) try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Blueprint Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::ultra();
    cfg.quality.parseFromArgv(argc, argv);
    
    // Force enable blueprint
    cfg.quality.blueprintEnabled = true;
    cfg.postProcess.blueprintStrength = 1.0f;
    cfg.postProcess.blueprintGridScale = 50.0f;
    cfg.postProcess.blueprintBackgroundColor = math::vec4(0.05f, 0.2f, 0.5f, 1.0f);
    cfg.postProcess.blueprintLineColor = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
    
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(), 64, 64);

    pbr::Material mtlGround{};
    mtlGround.baseColorFactor = math::vec4(0.5f, 0.5f, 0.5f, 1.0f);
    mtlGround.roughness = 0.9f;
    mtlGround.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlMetal{};
    mtlMetal.baseColorFactor = math::vec4(0.9f, 0.9f, 0.9f, 1.0f);
    mtlMetal.roughness = 0.3f;
    mtlMetal.metallic = 1.0f;
    MaterialHandle hMetal = engine.materials()->createMaterial(mtlMetal);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.5f, 0.5f, 0.5f);
    atmo.zenithTint = math::vec3(0.1f, 0.1f, 0.1f);
    atmo.worldRadiance = 0.5f;
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(1.0f, -1.0f, 1.0f));
    sun.color = math::vec3(1.0f, 0.9f, 0.8f);
    sun.radiance = 2.0f;
    sun.castsShadow = true;
    reg.slots[0] = sun;
    reg.activeCount = 1;
    engine.setLights(reg);

    double t = 0.0;
    int maxFrames = -1;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--frames" && i + 1 < argc) {
            maxFrames = std::stoi(argv[i + 1]);
        }
    }

    int frameCount = 0;
    while (!ctx.shouldClose()) {
        if (maxFrames > 0 && frameCount >= maxFrames) break;
        ctx.pollEvents();
        t += 1.0 / 60.0;
        frameCount++;

        Camera cam{
            .eye = math::vec3(15.0f * std::cos(t * 0.5), 8.0f, 15.0f * std::sin(t * 0.5)),
            .target = math::vec3(0.0f, 2.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, 0.0f)), math::vec3(20.0f, 0.1f, 20.0f));
            draw.draw(cube, hGround, floor);

            math::vec3 centerPos(0.0f, 3.0f, 0.0f);
            math::mat4 centerCore = glm::scale(glm::translate(math::mat4(1.0f), centerPos), math::vec3(2.5f));
            centerCore = glm::rotate(centerCore, (float)t, math::vec3(1.0f, 1.0f, 0.0f));
            draw.draw(cube, hMetal, centerCore);

            for (int i = 0; i < 5; ++i) {
                float angle = (float)i * 1.25f + (float)t;
                math::vec3 pos(6.0f * std::cos(angle), 1.0f + 2.0f * std::sin(angle * 2.0f), 6.0f * std::sin(angle));
                math::mat4 orbit = glm::scale(glm::translate(math::mat4(1.0f), pos), math::vec3(1.0f));
                draw.draw(sphere, hMetal, orbit);
            }

            draw.drawText("Blueprint Stylization Effect", math::vec2(20.0f, 20.0f), 28.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx blueprint showcase demo] fatal: %s\n", e.what());
    return 1;
}
