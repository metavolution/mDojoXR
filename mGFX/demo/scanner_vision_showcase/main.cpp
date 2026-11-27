// demo/scanner_vision_showcase/main.cpp — Scanner Vision Showcase
//
// Demonstrates:
// - Scanner Vision Effect (Phase 14.0)
// - Dynamic Engine APIs for Scanner Vision

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Scanner Vision Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::ultra(); 
    
    // Enable scanner vision
    cfg.quality.scannerVisionEnabled = true;
    cfg.postProcess.scannerVisionThickness = 0.05f;
    cfg.postProcess.scannerVisionColor = math::vec4(0.0f, 1.0f, 0.5f, 1.0f);
    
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

    // Materials
    pbr::Material mtlGround{};
    mtlGround.baseColorFactor = math::vec4(0.15f, 0.15f, 0.15f, 1.0f);
    mtlGround.roughness = 0.9f;
    mtlGround.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlMetal{};
    mtlMetal.baseColorFactor = math::vec4(0.9f, 0.9f, 0.9f, 1.0f); 
    mtlMetal.roughness = 0.2f;
    mtlMetal.metallic = 1.0f;
    MaterialHandle hMetal = engine.materials()->createMaterial(mtlMetal);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.05f, 0.05f, 0.05f);
    atmo.zenithTint = math::vec3(0.02f, 0.02f, 0.02f);
    atmo.worldRadiance = 0.1f;
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(1.0f, -1.0f, 1.0f));
    sun.color = math::vec3(1.0f, 1.0f, 1.0f); 
    sun.radiance = 2.0f; 
    sun.castsShadow = true;
    reg.slots[0] = sun;
    reg.activeCount = 1;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;
        
        // Time-based scanner vision color and thickness modification via the Engine APIs
        float pulse = (std::sin(t * 2.0) * 0.5f + 0.5f);
        auto post = engine.postProcessSettings();
        post.scannerVisionThickness = 0.02f + pulse * 0.06f;
        post.scannerVisionColor = math::vec4(pulse, 1.0f - pulse, 1.0f, 1.0f);
        engine.setPostProcessSettings(post);

        Camera cam{
            .eye = math::vec3(15.0f * std::cos(t * 0.3), 5.0f, 15.0f * std::sin(t * 0.3)),
            .target = math::vec3(0.0f, 2.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, 0.0f)), math::vec3(40.0f, 0.1f, 40.0f));
            draw.draw(cube, hGround, floor);

            math::vec3 centerPos(0.0f, 2.0f, 0.0f);
            math::mat4 centerCore = glm::scale(glm::translate(math::mat4(1.0f), centerPos), math::vec3(2.0f));
            draw.draw(sphere, hMetal, centerCore);

            for (int i = 0; i < 5; ++i) {
                float angle = (float)i * 1.256f;
                math::vec3 pos(6.0f * std::cos(angle), 1.0f, 6.0f * std::sin(angle));
                math::mat4 monolith = glm::scale(glm::translate(math::mat4(1.0f), pos), math::vec3(1.0f, 2.0f, 1.0f));
                draw.draw(cube, hMetal, monolith);
            }

            draw.drawText("Scanner Vision Showcase", math::vec2(20.0f, 20.0f), 28.0f);
            draw.drawText("Pulse and Thickness modified via API", math::vec2(20.0f, 50.0f), 18.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx scanner vision showcase demo] fatal: %s\n", e.what());
    return 1;
}
