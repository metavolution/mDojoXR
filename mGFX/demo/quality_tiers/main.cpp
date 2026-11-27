// demo/quality_tiers/main.cpp — AAA-style render-quality toggle demo.
//
// Renders the same little still life — three spheres + one glass sphere
// + a translucent overlay text — at whichever quality tier (and per-feature
// override) the user requests on the command line. Set the bar high or low
// without touching the demo code:
//
//   ./mgfx_demo_quality_tiers --quality=basic
//   ./mgfx_demo_quality_tiers --quality=standard
//   ./mgfx_demo_quality_tiers --quality=high
//   ./mgfx_demo_quality_tiers --quality=ultra
//   ./mgfx_demo_quality_tiers --no-bloom --no-shadows
//   ./mgfx_demo_quality_tiers --quality=basic --bloom --tonemap
//   ./mgfx_demo_quality_tiers --config=mgfx-render.conf
//
// What you should see at each tier:
//
//   Basic   — flat-PBR opaque spheres, no halos, no shadows, no glass
//             pane, no text overlay. Smallest baseline pipeline. Always
//             works, runs fast on every GPU.
//   Standard — current mGFX default: cascaded shadows + bloom + glass
//             pane + tonemap + on-screen HUD text.
//   High     — Standard with bigger shadow map (4096) and 6-mip bloom.
//   Ultra    — High + reserved-feature flags preflipped (AO/SSR/Volumetric/
//             Refraction). Engine logs which ones aren't implemented yet.
//
// The demo's CALL SITES never branch on tier — `Drawable::drawText` and
// `drawTranslucent` silently no-op when their feature is off. That's the
// AAA contract: the application code stays clean, the engine handles
// fan-out.

#include <cstdio>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"

using namespace mgfx;

int main(int argc, const char** argv) try {
    // Step 1 — pick a starting tier (Standard by default), then let the
    // CLI / config-file refine it. Files apply first and CLI flags win last;
    // reject invalid render intent before constructing any native owners.
    RenderQuality quality = RenderQuality::standard();
    const auto qualityParse = quality.parseFromArgvDetailed(argc, argv);
    if (!qualityParse.success) {
        std::fprintf(stderr, "Render quality: %s\n", qualityParse.diagnostic.message.c_str());
        return 2;
    }

    // Step 2 — feed the resolved struct to the Engine config.
    Engine::Config cfg{};
    cfg.quality                  = quality;
    cfg;
    cfg.validateShaderContract   = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir          = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    // Font is optional — if textOverlay is off, this is a no-op.
    cfg.text.fontPath                 = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight          = 22.0f;
#endif

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, cfg);

    // Step 3 — run the scene.  Notice nothing below this line knows or
    // cares which features were enabled — drawText / drawTranslucent
    // silently degrade when their feature is off.
    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(),
                                            /*radius*/0.45f,
                                            /*meridians*/64, /*parallels*/32);

    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.18f, 0.22f, 0.30f);
    atmo.zenithTint    = math::vec3(0.06f, 0.09f, 0.16f);
    atmo.worldRadiance = 0.35f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind                = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(0.4f, -1.0f, -0.4f);
    reg.slots[0].color               = math::vec3(1.0f, 0.96f, 0.88f);
    reg.slots[0].radiance            = 2.4f;
    reg.slots[0].castsShadow         = true;
    reg.slots[1].kind                = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = math::vec3(-0.5f, -0.3f, 0.6f);
    reg.slots[1].color               = math::vec3(0.55f, 0.70f, 1.0f);
    reg.slots[1].radiance            = 0.7f;
    engine.setLights(reg);

    pbr::Material warm{};
    warm.baseColorFactor   = math::vec4(0.85f, 0.55f, 0.35f, 1.0f);
    warm.metallic          = 0.10f;
    warm.roughness         = 0.4f;
    const auto hWarm = engine.materials()->createMaterial(warm);

    pbr::Material cool{};
    cool.baseColorFactor   = math::vec4(0.30f, 0.55f, 0.85f, 1.0f);
    cool.metallic          = 0.05f;
    cool.roughness         = 0.6f;
    const auto hCool = engine.materials()->createMaterial(cool);

    pbr::Material metal{};
    metal.baseColorFactor  = math::vec4(0.90f, 0.91f, 0.93f, 1.0f);
    metal.metallic         = 1.0f;
    metal.roughness         = 0.18f;
    const auto hMetal = engine.materials()->createMaterial(metal);

    pbr::Material glass{};
    glass.baseColorFactor   = math::vec4(0.85f, 0.92f, 1.0f, 0.32f);
    glass.metallic          = 0.0f;
    glass.roughness         = 0.05f;
    const auto hGlass = engine.materials()->createMaterial(glass);

    Camera cam{
        .eye      = math::vec3(0.0f, 0.6f, 4.5f),
        .target   = math::vec3(0.0f, 0.0f, 0.0f),
        .fovYRad  = math::radians(45.0f),
    };

    auto translate = [](float x, float y, float z) {
        return glm::translate(math::mat4(1.0f), math::vec3(x, y, z));
    };

    // Persistent scene-summary text. Engine drops it on the floor when
    // textOverlay is off — call site stays clean.
    const std::string banner = std::string("RenderQuality: ") +
                                qualityTierName(quality.tier) +
                                "  |  see --help in main.cpp for toggles";

    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        engine.runFrame(cam, [&](Drawable& draw) {
            // Three opaque spheres — always rendered regardless of tier.
            draw.draw(sphere, hWarm,  translate(-1.6f, 0.0f, -0.5f));
            draw.draw(sphere, hCool,  translate( 0.0f, 0.0f, -0.5f));
            draw.draw(sphere, hMetal, translate( 1.6f, 0.0f, -0.5f));

            // One translucent glass sphere in front of the metal one.
            // Silently dropped at Basic tier (translucent disabled).
            draw.drawTranslucent(sphere, hGlass,
                                  translate(1.6f, 0.0f, 0.6f));

            // Text overlay — silently dropped at Basic tier (text off).
            draw.drawText(banner, math::vec2(20.0f, 20.0f), 22.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx quality_tiers demo] fatal: %s\n", e.what());
    return 1;
}
