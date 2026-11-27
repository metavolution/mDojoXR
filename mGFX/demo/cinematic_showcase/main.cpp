// demo/cinematic_showcase/main.cpp — Comprehensive engine capability showcase.
//
// Demonstrates:
// - Volumetric 3D Clouds & Weather (Precipitation)
// - Post-Process Stack: HDR, Auto-Exposure, Bloom, God Rays, Depth of Field
// - Screen Space Ambient Occlusion (SSAO) & Screen Space Reflections (SSR)
// - GPU-Driven Frustum Culling (massive instance count)

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"
#include "mgfx/scene/UniversalAssetLoader.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Cinematic Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    // Turn all features ON to max quality
    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::ultra(); // Enable everything
    
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif

    cfg.quality.volumetricLightingEnabled = true;
    cfg.postProcess.volumetricStrength = 1.0f;
    cfg.postProcess.volumetricDistanceDensity = 0.01f;
    cfg.postProcess.volumetricHeightFalloff = 0.1f;
    cfg.postProcess.volumetricTint = math::vec4(0.5f, 0.5f, 0.6f, 1.0f);
    cfg.postProcess.colorGradingSlope = math::vec4(1.2f, 1.1f, 0.9f, 1.0f);
    cfg.postProcess.colorGradingOffset = math::vec4(-0.05f, 0.0f, 0.05f, 0.0f);
    cfg.postProcess.colorGradingPower = math::vec4(1.1f, 1.1f, 1.1f, 1.0f);
    cfg.postProcess.colorGradingSaturation = 1.2f;

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(), 64, 64);

    // Materials
    pbr::Material mtlGround{};
    mtlGround.baseColorFactor = math::vec4(0.1f, 0.2f, 0.1f, 1.0f);
    mtlGround.roughness = 0.8f;
    mtlGround.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlMetal{};
    mtlMetal.baseColorFactor = math::vec4(0.8f, 0.8f, 0.9f, 1.0f);
    mtlMetal.roughness = 0.1f;
    mtlMetal.metallic = 1.0f;
    MaterialHandle hMetal = engine.materials()->createMaterial(mtlMetal);

    pbr::Material mtlGlass{};
    mtlGlass.baseColorFactor = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
    mtlGlass.roughness = 0.05f;
    mtlGlass.metallic = 0.0f;
    mtlGlass.transmissionFactor = 1.0f;
    mtlGlass.ior = 1.5f;
    MaterialHandle hGlass = engine.materials()->createMaterial(mtlGlass);

    pbr::Material mtlEmissive{};
    mtlEmissive.baseColorFactor = math::vec4(1.0f, 0.5f, 0.0f, 1.0f);
    mtlEmissive.emissiveFactor = math::vec3(40.0f, 10.0f, 2.0f);
    mtlEmissive.emissiveStrength = 1.0f;
    MaterialHandle hEmissive = engine.materials()->createMaterial(mtlEmissive);

    // Dramatic Sunset Atmosphere
    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.8f, 0.3f, 0.1f);
    atmo.zenithTint = math::vec3(0.1f, 0.2f, 0.4f);
    atmo.worldRadiance = 1.0f;
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(-1.0f, -0.2f, -1.0f));
    sun.color = math::vec3(1.0f, 0.8f, 0.6f);
    sun.radiance = 800.0f; // Very bright warm sun for god rays
    sun.castsShadow = true;
    reg.slots[0] = sun;
    
    pbr::LightDescriptor pointL{};
    pointL.kind = pbr::LightKind::Point;
    pointL.positionOrDirection = math::vec3(0.0f, 2.0f, 0.0f);
    pointL.color = math::vec3(1.0f, 0.2f, 0.05f);
    pointL.radiance = 500.0f;
    pointL.rangeMeters = 15.0f;
    pointL.castsShadow = true;
    reg.slots[1] = pointL;
    
    reg.activeCount = 2;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        // Animate time for weather & clouds
        pbr::Weather w{};
        w.rainIntensity = 0.5f;
        w.snowIntensity = 0.5f;
        w.windSpeed = (float)t * 0.1f;
        w.windDir = math::vec3(1.0f, 0.0f, 0.0f);
        engine.setWeather(w);

        Camera cam{
            .eye = math::vec3(15.0f * std::cos(t * 0.2), 5.0f, 15.0f * std::sin(t * 0.2)),
            .target = math::vec3(0.0f, 1.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            // Ground Plane
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, -1.0f, 0.0f)), math::vec3(30.0f, 0.1f, 30.0f));
            draw.draw(cube, hGround, floor);

            // Centerpiece: Giant Glass Sphere with Emissive core
            math::mat4 centerCore = glm::translate(math::mat4(1.0f), math::vec3(0.0f, 2.0f, 0.0f));
            draw.draw(sphere, hEmissive, centerCore);

            math::mat4 centerShell = glm::scale(centerCore, math::vec3(2.5f));
            draw.draw(sphere, hGlass, centerShell);

            // Orbiting Metal Monoliths
            for (int i = 0; i < 5; ++i) {
                float angle = (float)i * 1.256f + (float)t * 0.5f;
                math::vec3 pos(8.0f * std::cos(angle), 1.0f + 2.0f * std::sin(angle * 2.0f), 8.0f * std::sin(angle));
                math::mat4 monolith = glm::scale(glm::translate(math::mat4(1.0f), pos), math::vec3(1.0f, 4.0f, 1.0f));
                
                // Spin monolith
                monolith = glm::rotate(monolith, (float)t, math::vec3(0, 1, 0));
                draw.draw(cube, hMetal, monolith);
            }
            
            draw.drawText("Cinematic Showcase\n[Ultra Tier Active + ASC CDL]", math::vec2(20.0f, 20.0f), 24.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx cinematic showcase demo] fatal: %s\n", e.what());
    return 1;
}
