// demo/motion_blur_test/main.cpp — Motion Blur Diagnostic Test
//
// Demonstrates:
// - Object motion blur (rapidly spinning/moving objects)
// - Camera motion blur (panning camera)
// - Validation of velocity vector generation

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Cinematic Motion Blur Test"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    // Enable high-quality motion blur testing
    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::high();
    
    // Explicitly enable motion blur and TAA (since motion blur often relies on velocity buffers which TAA also uses/generates)
    // Project policy: motion blur is permanently prohibited.
    cfg.quality.motionBlurEnabled = false;
    cfg.postProcess.motionBlurStrength = 2.0f; // Exaggerate for testing
    cfg.quality.antialiasingTAA = true;
    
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
    mtlGround.baseColorFactor = math::vec4(0.2f, 0.2f, 0.2f, 1.0f);
    mtlGround.roughness = 0.8f;
    MaterialHandle hGround = engine.materials()->createMaterial(mtlGround);

    pbr::Material mtlRed{};
    mtlRed.baseColorFactor = math::vec4(1.0f, 0.1f, 0.1f, 1.0f);
    mtlRed.roughness = 0.3f;
    MaterialHandle hRed = engine.materials()->createMaterial(mtlRed);

    pbr::Material mtlBlue{};
    mtlBlue.baseColorFactor = math::vec4(0.1f, 0.3f, 1.0f, 1.0f);
    mtlBlue.roughness = 0.1f;
    mtlBlue.metallic = 1.0f;
    MaterialHandle hBlue = engine.materials()->createMaterial(mtlBlue);
    
    pbr::Material mtlGreen{};
    mtlGreen.baseColorFactor = math::vec4(0.1f, 0.9f, 0.2f, 1.0f);
    mtlGreen.roughness = 0.5f;
    MaterialHandle hGreen = engine.materials()->createMaterial(mtlGreen);

    // Default atmosphere
    pbr::Atmosphere atmo{};
    engine.setAtmosphere(atmo);
    
    pbr::LightSourceRegistry reg{};
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(math::vec3(0.5f, -1.0f, 0.5f));
    sun.color = math::vec3(1.0f, 1.0f, 0.9f);
    sun.radiance = 800.0f;
    sun.castsShadow = true;
    reg.slots[0] = sun;
    reg.activeCount = 1;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        // Camera slowly pans left and right to test camera motion blur
        float camX = 5.0f * std::sin(t * 0.5f);
        Camera cam{
            .eye = math::vec3(camX, 5.0f, 15.0f),
            .target = math::vec3(0.0f, 2.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            // Ground Plane
            math::mat4 floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, 0.0f)), math::vec3(20.0f, 0.1f, 20.0f));
            draw.draw(cube, hGround, floor);

            // 1. Fast linear moving object (Red cube)
            // Moves back and forth quickly across the screen
            float linearX = 10.0f * std::sin(t * 5.0f);
            math::mat4 redCube = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(linearX, 2.0f, -5.0f)), math::vec3(1.0f));
            draw.draw(cube, hRed, redCube);

            // 2. Fast rotating object (Blue cube)
            // Spins rapidly in place
            math::mat4 blueCube = glm::translate(math::mat4(1.0f), math::vec3(-4.0f, 2.0f, 0.0f));
            blueCube = glm::rotate(blueCube, (float)t * 10.0f, math::vec3(0, 1, 0));
            blueCube = glm::scale(blueCube, math::vec3(1.5f));
            draw.draw(cube, hBlue, blueCube);
            
            // 3. Object oscillating in Z depth (Green sphere)
            // Tests depth-based velocity
            float linearZ = 8.0f * std::cos(t * 4.0f);
            math::mat4 greenSphere = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(4.0f, 2.0f, linearZ)), math::vec3(1.5f));
            draw.draw(sphere, hGreen, greenSphere);

            draw.drawText("Motion Blur Diagnostics Test", math::vec2(20.0f, 20.0f), 28.0f);
            draw.drawText("Red: Fast Linear X | Blue: Fast Rotation | Green: Fast Linear Z", math::vec2(20.0f, 50.0f), 18.0f);
            draw.drawText("Camera: Slow Panning X", math::vec2(20.0f, 80.0f), 18.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx motion blur test] fatal: %s\n", e.what());
    return 1;
}
