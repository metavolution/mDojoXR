// demo/torus_showcase/main.cpp — showcase for the new Torus primitive.
// Creates a scene with an intertwined structure of glowing toruses.

#include <cmath>
#include <cstdio>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Torus Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality.bloomEnabled = true;
    cfg.quality.ambientOcclusionEnabled = true;
    
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif
    Engine engine(ctx, swap, loop, cfg);

    // Create our new Torus primitive!
    vk::Mesh torus = vk::Mesh::makeTorus(engine.context(), 2.0f, 0.4f, 64, 32);
    
    // Materials
    pbr::Material mtlGlow{};
    mtlGlow.baseColorFactor = math::vec4(0.1f, 0.5f, 1.0f, 1.0f);
    mtlGlow.emissiveFactor = math::vec3(0.2f, 0.6f, 1.0f);
    mtlGlow.emissiveStrength = 4.0f;
    mtlGlow.metallic = 0.8f;
    mtlGlow.roughness = 0.2f;
    MaterialHandle hMtlGlow = engine.materials()->createMaterial(mtlGlow);

    pbr::Material mtlMetal{};
    mtlMetal.baseColorFactor = math::vec4(1.0f, 0.8f, 0.3f, 1.0f);
    mtlMetal.metallic = 1.0f;
    mtlMetal.roughness = 0.1f;
    MaterialHandle hMtlMetal = engine.materials()->createMaterial(mtlMetal);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.05f, 0.05f, 0.1f);
    atmo.zenithTint = math::vec3(0.01f, 0.01f, 0.02f);
    atmo.worldRadiance = 1.0f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(1.0f, -1.0f, 1.0f);
    reg.slots[0].color = math::vec3(1.0f, 0.95f, 0.9f);
    reg.slots[0].radiance = 2.0f;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        float camX = std::sin(t * 0.5f) * 12.0f;
        float camZ = std::cos(t * 0.5f) * 12.0f;

        Camera cam{
            .eye = math::vec3(camX, 5.0f + std::sin(t * 0.3f) * 3.0f, camZ),
            .target = math::vec3(0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            // Draw a central glowing torus
            math::mat4 M1 = glm::rotate(math::mat4(1.0f), (float)t, math::vec3(1.0f, 0.5f, 0.0f));
            draw.draw(torus, hMtlGlow, M1);

            // Draw an intersecting metallic torus
            math::mat4 M2 = glm::rotate(math::mat4(1.0f), (float)-t * 0.7f, math::vec3(0.0f, 0.5f, 1.0f));
            M2 = glm::rotate(M2, 1.5708f, math::vec3(1.0f, 0.0f, 0.0f));
            draw.draw(torus, hMtlMetal, M2);

            draw.drawText("Torus Primitive Showcase\nProcedurally generated geometry", math::vec2(20.0f, 20.0f), 24.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx torus_showcase demo] fatal: %s\n", e.what());
    return 1;
}
