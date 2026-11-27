// demo/auto_exposure/main.cpp — showcase for the Auto-Exposure feature.
//
// This demo sets up a dark tunnel with a very bright emissive light source at the end.
// The camera slowly moves in and out of the dark tunnel, while Auto-Exposure is periodically toggled
// to demonstrate how the compute shader adjusts the overall exposure based on the frame's luminance histogram.

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Auto-Exposure Demo"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif
    
    // Enable auto-exposure initially
    cfg.postProcess.autoExposureEnabled = true;

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    
    // Dark material for the tunnel
    pbr::Material mtlDark{};
    mtlDark.baseColorFactor = math::vec4(0.05f, 0.05f, 0.05f, 1.0f);
    mtlDark.metallic = 0.0f;
    mtlDark.roughness = 0.9f;
    MaterialHandle hDark = engine.materials()->createMaterial(mtlDark);

    // Very bright material at the end of the tunnel
    pbr::Material mtlBright{};
    mtlBright.baseColorFactor = math::vec4(1.0f, 0.8f, 0.6f, 1.0f);
    mtlBright.emissiveFactor = math::vec3(80.0f, 60.0f, 40.0f);
    mtlBright.emissiveStrength = 1.0f;
    MaterialHandle hBright = engine.materials()->createMaterial(mtlBright);

    // Minimal atmosphere so we rely mostly on the emissive light for luminance
    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.01f);
    atmo.zenithTint = math::vec3(0.01f);
    atmo.worldRadiance = 0.02f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        // Toggle auto-exposure every 4 seconds to show the difference
        bool aeEnabled = std::fmod(t, 8.0) < 4.0;
        engine.setAutoExposureEnabled(aeEnabled);

        // Oscillate camera Z between -2.0 (inside tunnel) and 6.0 (outside)
        float camZ = 2.0f + 4.0f * std::cos(t * 1.5f);
        Camera cam{
            .eye = math::vec3(0.0f, 0.0f, camZ),
            .target = math::vec3(0.0f, 0.0f, -10.0f),
            .fovYRad = math::radians(50.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            // Draw a tunnel out of scaled cubes (floor, ceiling, left, right)
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, -2.0f, -4.0f)), math::vec3(2.0f, 0.1f, 10.0f));
            math::mat4 ceil  = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f,  2.0f, -4.0f)), math::vec3(2.0f, 0.1f, 10.0f));
            math::mat4 left  = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(-2.0f, 0.0f, -4.0f)), math::vec3(0.1f, 2.0f, 10.0f));
            math::mat4 right = glm::scale(glm::translate(math::mat4(1.0f), math::vec3( 2.0f, 0.0f, -4.0f)), math::vec3(0.1f, 2.0f, 10.0f));
            
            draw.draw(cube, hDark, floor);
            draw.draw(cube, hDark, ceil);
            draw.draw(cube, hDark, left);
            draw.draw(cube, hDark, right);
            
            // Draw the bright emissive object at the far end of the tunnel
            math::mat4 brightObj = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, -12.0f)), math::vec3(1.5f));
            draw.draw(cube, hBright, brightObj);

            // UI
            std::string text = aeEnabled ? "Auto-Exposure: ON\n(Adjusting to brightness)" : "Auto-Exposure: OFF\n(Fixed exposure)";
            draw.drawText(text, math::vec2(20.0f, 20.0f), 24.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx auto_exposure demo] fatal: %s\n", e.what());
    return 1;
}
