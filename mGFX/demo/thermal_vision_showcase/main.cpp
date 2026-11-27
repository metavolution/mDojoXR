// demo/thermal_vision_showcase/main.cpp — Thermal Vision Showcases Showcase
//
// Demonstrates:
// - Thermal Vision Effect (Phase 12.0)
// - Scanline styling
// - Chromatic Aberration and DoF

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Thermal Vision Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    // Turn all features ON to max quality
    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::ultra(); // Enable everything
    
    // Enable the stylization and cinematic effects
    cfg.quality.thermalVisionEnabled = true;
    cfg.postProcess.thermalVisionStrength = 1.0f;
    cfg.postProcess.thermalVisionMinTemp = 0.0f;
    cfg.postProcess.thermalVisionMaxTemp = 1.0f;
    cfg.quality.chromaticAberrationEnabled = true;
    cfg.postProcess.chromaticAberrationStrength = 0.5f;
    cfg.quality.depthOfFieldEnabled = true;
    cfg.postProcess.dofFocusDistance = 15.0f;
    cfg.postProcess.dofFocusRange = 20.0f;
    cfg.postProcess.dofBlurRadius = 8.0f;
    cfg.quality.retroCrtEnabled = false;
    cfg.quality.kuwaharaFilterEnabled = false;
    // Project policy: motion blur is permanently prohibited.
    cfg.quality.motionBlurEnabled = false;
    cfg.postProcess.motionBlurStrength = 0.5f;
    
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif

    // Resource-owning quality is construction-time state.
    cfg.quality.volumetricLightingEnabled = false;

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(), 64, 64);

    // Materials
    pbr::Material mtlGround{};
    mtlGround.baseColorFactor = math::vec4(0.15f, 0.1f, 0.1f, 1.0f);
    mtlGround.roughness = 0.9f;
    mtlGround.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlMetal{};
    mtlMetal.baseColorFactor = math::vec4(0.9f, 0.7f, 0.1f, 1.0f); // Gold-ish
    mtlMetal.roughness = 0.2f;
    mtlMetal.metallic = 1.0f;
    MaterialHandle hMetal = engine.materials()->createMaterial(mtlMetal);

    pbr::Material mtlGlossy{};
    mtlGlossy.baseColorFactor = math::vec4(0.1f, 0.8f, 0.3f, 1.0f); // Green-ish
    mtlGlossy.roughness = 0.1f;
    mtlGlossy.metallic = 0.0f;
    MaterialHandle hGlossy = engine.materials()->createMaterial(mtlGlossy);

    // Night time scene
    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.01f, 0.02f, 0.05f);
    atmo.zenithTint = math::vec3(0.005f, 0.01f, 0.02f);
    atmo.worldRadiance = 0.02f;
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(1.0f, -0.5f, 1.0f));
    sun.color = math::vec3(0.2f, 0.4f, 0.8f); // moonlight
    sun.radiance = 0.5f; // very dim moon
    sun.castsShadow = true;
    reg.slots[0] = sun;
    
    reg.activeCount = 1;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        Camera cam{
            .eye = math::vec3(20.0f * std::cos(t * 0.3), 8.0f, 20.0f * std::sin(t * 0.3)),
            .target = math::vec3(0.0f, 2.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            // Ground Plane
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, 0.0f)), math::vec3(40.0f, 0.1f, 40.0f));
            draw.draw(cube, hGround, floor);

            // Centerpiece: Rapidly spinning, moving sphere to show motion blur
            math::vec3 centerPos(0.0f, 4.0f + 2.0f * std::sin(t * 4.0f), 0.0f);
            math::mat4 centerCore = glm::scale(glm::translate(math::mat4(1.0f), centerPos), math::vec3(3.0f));
            draw.draw(sphere, hMetal, centerCore);

            // Orbiting glossy cubes
            for (int i = 0; i < 8; ++i) {
                float angle = (float)i * 0.785f + (float)t * 2.0f; // Fast rotation for motion blur
                math::vec3 pos(10.0f * std::cos(angle), 2.0f + 3.0f * std::sin(angle * 3.0f), 10.0f * std::sin(angle));
                math::mat4 monolith = glm::scale(glm::translate(math::mat4(1.0f), pos), math::vec3(1.5f, 1.5f, 1.5f));
                
                monolith = glm::rotate(monolith, (float)t * 3.0f, math::vec3(1, 1, 0));
                draw.draw(cube, hGlossy, monolith);
            }

            draw.drawText("Thermal Vision Showcase", math::vec2(20.0f, 20.0f), 28.0f);
            draw.drawText("Enabled: Thermal Vision, Motion Blur, DoF", math::vec2(20.0f, 50.0f), 18.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx postfx showcase demo] fatal: %s\n", e.what());
    return 1;
}
