// A small production API consumer for surface-only water. This is an integration
// example, not visual or GPU qualification of the water/reflection paths.
#include <cstdio>
#include <cstring>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"
#include "mgfx/pbr/RenderSchema.h"

using namespace mgfx;

int main(int argc, const char** argv) try {
    bool planar = true;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--no-planar") == 0) {
            planar = false;
        } else if (std::strcmp(argv[i], "--help") == 0) {
            std::printf("Usage: %s [--no-planar]\n", argv[0]);
            return 0;
        } else {
            std::fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }

    // Surface-only water consumes neither captured scene color nor depth. Keep
    // refraction disabled at construction so capture targets are not owned.
    Engine::Config cfg{};
    // High admits atmosphere IBL, which with the default Stable ambient
    // probe selects the extended Stage-3 mesh fragment recipe.
    cfg.quality = RenderQuality::high();
    cfg.quality.presentationPath = PresentationPath::HdrComposite;
    cfg.quality.compositeSamples = 1;
    cfg.quality.translucentEnabled = true;
    cfg.quality.refractionEnabled = false;
    // High's atmosphere admission selects Stage 3; the analytical sky is
    // sufficient here, so no real environment cubes need to be baked.
    cfg.quality.envIBLEnabled = false;
    cfg.quality.bloomEnabled = false;
    cfg.quality.shadowsEnabled = false;
    cfg.quality.shadowAtlasEnabled = false;
    cfg.quality.textOverlayEnabled = false;
    cfg.clusteredStudioPbr = true;
    cfg.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif

    vk::Context::CreateInfo contextInfo{
        .width = 1280, .height = 720, .title = "mGFX - surface water",
    };
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    vk::Context ctx(contextInfo);
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);
    Engine engine(ctx, swap, loop, cfg);
    if (planar) engine.setPlanarReflectionPlane(0.0f, 0.5f);

    vk::Mesh waterPlane = vk::Mesh::makePlane(engine.context(), 12.0f, 1);
    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(), 0.65f, 32, 16);

    pbr::Material water{};
    water.baseColorFactor = math::vec4(0.06f, 0.32f, 0.38f, 0.8f);
    water.roughness = 0.12f;
    water.ior = 1.33f;
    water.transmissionFactor = 0.8f;
    water.sceneDepthWater = true;
    const auto waterHandle = engine.materials()->createMaterial(water);

    pbr::Material warm{};
    warm.baseColorFactor = math::vec4(0.85f, 0.32f, 0.12f, 1.0f);
    warm.roughness = 0.45f;
    const auto warmHandle = engine.materials()->createMaterial(warm);
    pbr::Material pale{};
    pale.baseColorFactor = math::vec4(0.75f, 0.82f, 0.76f, 1.0f);
    pale.roughness = 0.35f;
    const auto paleHandle = engine.materials()->createMaterial(pale);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.65f, 0.75f, 0.8f);
    atmo.zenithTint = math::vec3(0.12f, 0.25f, 0.48f);
    atmo.worldRadiance = 0.8f;
    engine.setAtmosphere(atmo);
    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = math::vec3(-0.4f, -1.0f, -0.3f);
    lights.slots[0].color = math::vec3(1.0f, 0.93f, 0.8f);
    lights.slots[0].radiance = 3.0f;
    engine.setLights(lights);

    Camera camera{
        .eye = math::vec3(0.0f, 3.4f, 6.8f),
        .target = math::vec3(0.0f, 0.3f, -0.5f),
        .fovYRad = math::radians(48.0f),
    };
    const std::uint32_t waterFlags = pbr::kFeatureFlagWaterSurfaceOnly |
        (planar ? pbr::kFeatureFlagPlanarReflection : 0u);
    try {
        while (!ctx.shouldClose()) {
            ctx.pollEvents();
            engine.runFrame(camera, [&](Drawable& draw) {
                auto column = glm::translate(math::mat4(1.0f), math::vec3(-1.4f, 1.0f, -1.2f));
                column = glm::scale(column, math::vec3(0.45f, 1.0f, 0.45f));
                draw.draw(cube, warmHandle, column);
                auto ball = glm::translate(math::mat4(1.0f), math::vec3(1.1f, 0.65f, -0.8f));
                draw.draw(sphere, paleHandle, ball);
                draw.drawTranslucent(waterPlane, waterHandle, math::mat4(1.0f),
                                     math::vec4(1.0f), pbr::RenderMode::Full, waterFlags);
            });
        }
    } catch (...) {
        // Retire accepted use before borrowed meshes leave this scope.
        engine.waitIdle();
        throw;
    }
    engine.waitIdle();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx surface_water demo] fatal: %s\n", e.what());
    return 1;
}
