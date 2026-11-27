// demo/weather_showcase/main.cpp
#include <cmath>
#include <cstdio>
#include <vector>
#include <chrono>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"
#include "mgfx/scene/UniversalAssetLoader.h"
#include "mgfx/pbr/MaterialPack.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Dynamic Weather Systems Showcase"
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
    cfg.quality = RenderQuality::ultra();
    
    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh ground = vk::Mesh::makeCube(engine.context());
    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(), 32, 32);

    pbr::Material groundMtl{};
    groundMtl.baseColorFactor = math::vec4(0.2f, 0.4f, 0.2f, 1.0f);
    groundMtl.roughness = 0.9f;
    groundMtl.metallic = 0.0f;
    MaterialHandle hGround = engine.materials()->createMaterial(groundMtl);
    
    pbr::Material sphereMtl{};
    sphereMtl.baseColorFactor = math::vec4(0.8f, 0.1f, 0.1f, 1.0f);
    sphereMtl.roughness = 0.1f;
    sphereMtl.metallic = 0.8f;
    MaterialHandle hSphere = engine.materials()->createMaterial(sphereMtl);

    pbr::Atmosphere baseAtmo{};
    baseAtmo.horizonTint = math::vec3(0.5f, 0.6f, 0.8f);
    baseAtmo.zenithTint = math::vec3(0.1f, 0.3f, 0.6f);
    baseAtmo.worldRadiance = 1.0f;
    
    pbr::Weather weather{};
    
    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = math::vec3(0.5f, -1.0f, 0.5f);
    lights.slots[0].color = math::vec3(1.0f, 0.9f, 0.8f);
    lights.slots[0].radiance = 5.0f;
    lights.slots[0].castsShadow = true;

    auto startTime = std::chrono::high_resolution_clock::now();
    double prevTime = 0.0;

    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        auto now = std::chrono::high_resolution_clock::now();
        double currentTime = std::chrono::duration<double>(now - startTime).count();
        double dt = prevTime == 0.0 ? 0.016 : currentTime - prevTime;
        prevTime = currentTime;

        // Cycle through weather conditions every 10 seconds
        int cycle = static_cast<int>(currentTime / 10.0) % 4;
        float phase = std::fmod(currentTime, 10.0) / 10.0f; // 0 to 1
        
        float intensity = std::sin(phase * 3.14159f);
        if (intensity < 0.0f) intensity = 0.0f;

        std::string weatherText;
        weather = pbr::Weather{}; // reset

        switch (cycle) {
            case 0:
                weatherText = "Clear (No Weather)";
                break;
            case 1:
                weather.cloudCoverage = intensity;
                weather.fogDensity = intensity * 0.5f;
                weatherText = "Overcast / Foggy";
                break;
            case 2:
                weather.cloudCoverage = 0.8f * intensity;
                weather.rainIntensity = intensity;
                weather.wetness = intensity;
                weatherText = "Rain Storm";
                break;
            case 3:
                weather.cloudCoverage = 0.9f * intensity;
                weather.snowIntensity = intensity;
                weather.fogDensity = intensity * 0.3f;
                weatherText = "Snow Storm";
                break;
        }

        // Modulate sun intensity based on weather
        float sunMod = 1.0f - (weather.cloudCoverage * 0.8f);
        lights.slots[0].radiance = 5.0f * sunMod;

        engine.setAtmosphere(baseAtmo);
        engine.setWeather(weather);
        engine.setLights(lights);

        float camX = std::sin(currentTime * 0.2f) * 15.0f;
        float camZ = std::cos(currentTime * 0.2f) * 15.0f;

        Camera cam{
            .eye = math::vec3(camX, 5.0f, camZ),
            .target = math::vec3(0.0f, 1.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 M = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, -0.5f, 0.0f)), math::vec3(20.0f, 1.0f, 20.0f));
            draw.draw(ground, hGround, M);
            
            math::mat4 sM = glm::translate(math::mat4(1.0f), math::vec3(0.0f, 1.0f, 0.0f));
            draw.draw(sphere, hSphere, sM);

            char buf[256];
            std::snprintf(buf, sizeof(buf), "Dynamic Weather Showcase\nCondition: %s\nCloud/Rain/Snow: %.2f", weatherText.c_str(), intensity);
            draw.drawText(buf, math::vec2(20.0f, 20.0f), 24.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx weather demo] fatal: %s\n", e.what());
    return 1;
}
