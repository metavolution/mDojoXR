// demo/speed_lines_showcase/main.cpp — Speed Lines Showcase
//
// Demonstrates Phase 34.0: Screen Space Speed Lines / Anime Action Lines.

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Anime Action Speed Lines Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::high(); 
    
    // Enable our new feature!
    cfg.quality.speedLinesEnabled = true;
    cfg.postProcess.speedLinesStrength = 1.0f;
    cfg.postProcess.speedLinesColor = math::vec4(1.0f, 0.9f, 0.7f, 1.0f); // Bright golden lines
    
    // Enable motion blur for extra action feel
    // Project policy: motion blur is permanently prohibited.
    cfg.quality.motionBlurEnabled = false;
    cfg.postProcess.motionBlurStrength = 2.0f;
    
    // Also enable chromatic aberration to push the intense feel
    cfg.quality.chromaticAberrationEnabled = true;
    cfg.postProcess.chromaticAberrationStrength = 0.5f;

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
    mtlGround.baseColorFactor = math::vec4(0.1f, 0.1f, 0.1f, 1.0f);
    mtlGround.roughness = 0.8f;
    mtlGround.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlHero{};
    mtlHero.baseColorFactor = math::vec4(0.8f, 0.2f, 0.1f, 1.0f); // Red hero
    mtlHero.roughness = 0.3f;
    mtlHero.metallic = 0.8f;
    MaterialHandle hHero = engine.materials()->createMaterial(mtlHero);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.1f, 0.4f, 0.8f);
    atmo.zenithTint = math::vec3(0.02f, 0.05f, 0.2f);
    atmo.worldRadiance = 1.0f;
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(1.0f, -0.5f, -1.0f));
    sun.color = math::vec3(1.0f, 0.8f, 0.6f);
    sun.radiance = 800.0f;
    sun.castsShadow = true;
    reg.slots[0] = sun;
    reg.activeCount = 1;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        // Animate the speed line strength to pulse
        auto post = engine.postProcessSettings();
        post.speedLinesStrength = 0.5f + 0.5f * std::sin(t * 8.0f);
        engine.setPostProcessSettings(post);

        // Very dynamic camera rushing forward
        float camZ = 20.0f - std::fmod(t * 30.0f, 40.0f);
        Camera cam{
            .eye = math::vec3(0.0f, 2.0f, camZ),
            .target = math::vec3(0.0f, 1.0f, camZ - 10.0f),
            .fovYRad = math::radians(80.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            // Ground Plane
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, 0.0f)), math::vec3(100.0f, 0.1f, 100.0f));
            draw.draw(cube, hGround, floor);

            // Obstacles rushing past
            for (int i = 0; i < 20; ++i) {
                float zPos = -100.0f + (i * 10.0f);
                float xPos = ((i % 2 == 0) ? 1.0f : -1.0f) * (4.0f + std::sin(i * 1.5f) * 2.0f);
                
                math::vec3 pos(xPos, 1.0f, zPos);
                math::mat4 obstacle = glm::scale(glm::translate(math::mat4(1.0f), pos), math::vec3(1.0f, 2.0f, 1.0f));
                
                draw.draw(cube, hHero, obstacle);
            }

            draw.drawText("Phase 34.0: Speed Lines Showcase", math::vec2(20.0f, 20.0f), 28.0f);
            draw.drawText("Pulsing anime action lines dynamically rendered in post.", math::vec2(20.0f, 50.0f), 18.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx speed lines showcase] fatal: %s\n", e.what());
    return 1;
}
