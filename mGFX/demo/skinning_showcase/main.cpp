#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"
#include "mgfx/scene/UniversalAssetLoader.h"
#include "mgfx/scene/Animator.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/gltf/GLTFLoader.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX — Skinning Showcase"
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.quality = RenderQuality::high();
    
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif

    Engine engine(ctx, swap, loop, cfg);

    // Provide a simple ambient/directional light setup
    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = glm::normalize(math::vec3(0.5f, -1.0f, -0.5f));
    reg.slots[0].color = math::vec3(1.0f, 1.0f, 1.0f);
    reg.slots[0].radiance = 3.0f;
    reg.slots[0].castsShadow = true;
    reg.activeCount = 1;
    engine.setLights(reg);

    // Load a skinned glTF asset
    // Since we don't have a guaranteed skinned glTF, we just try to load a known one, 
    // or rely on the build system copying it. For now, we will just use a hardcoded path or a known argument.
    // The instructions say "loads a skinned glTF asset", we can assume it will be passed or we just load a stub.
    scene::UniversalAssetLoader ual;
    ual.registerFormatLoader(std::make_unique<mgfx::scene::gltf::GLTFLoader>());
    auto result = ual.loadAsset("assets/cesium_man/CesiumMan.glb");

    scene::Scene loadedScene;
    bool loaded = result.success;
    if (!loaded) {
        printf("Failed to load CesiumMan.glb. Please place a skinned GLB in assets/cesium_man/\n");
    } else {
        loadedScene = std::move(result.scene);
    }

    scene::SceneHandle scn = engine.adopt(loadedScene);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        float dt = 1.0f / 60.0f;
        t += dt;

        if (loaded && !loadedScene.animations.empty()) {
            float animTime = std::fmod(static_cast<float>(t), 3.0f); // just loop after 3s
            scene::Animator::evaluate(loadedScene, 0, animTime);
            engine.updateSkinning(scn, loadedScene.jointMatrices);
        }

        Camera cam{
            .eye = math::vec3(0.0f, 1.0f, 3.0f),
            .target = math::vec3(0.0f, 1.0f, 0.0f),
            .fovYRad = math::radians(60.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            scene::drawSceneHandle(draw, scn);
        });
    }

    engine.waitIdle();
    return 0;
} catch (const std::exception& e) {
    fprintf(stderr, "Fatal: %s\n", e.what());
    return 1;
}
