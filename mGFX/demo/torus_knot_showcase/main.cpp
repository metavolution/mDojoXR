// demo/torus_knot_showcase/main.cpp — showcase for Procedural Torus Knot Generation.
#include <cmath>
#include <cstdio>
#include <iterator>
#include <vector>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/Engine.h"
#include "mgfx/vk/Mesh.h"

using namespace mgfx;

namespace {

constexpr int kLatticeColumns = 7;
constexpr int kLatticeRows = 3;

void onShowcaseKey(GLFWwindow* window, int key, int, int action, int) {
    if (key == GLFW_KEY_Q && action == GLFW_PRESS) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }
}

} // namespace

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        // Keep this showcase consistent with the project's desktop-demo policy.
        .width = 2560,
        .height = 1440,
        .title = "mGFX — Torus Knot Demo",
        // Validation is invaluable during engine development, but this is a
        // release-style live showcase where validation overhead can dominate.
        .enableValidation = false,
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);
    glfwSetKeyCallback(ctx.window().glfw(), onShowcaseKey);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    // The lattice is intentionally geometry-centric: preserve crisp PBR while
    // avoiding quality features that do not add information to the grid.
    cfg.quality = RenderQuality::basic();
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 24.0f;
#endif
    Engine engine(ctx, swap, loop, cfg);

    // One mesh is reused for every lattice site: each cell differs only by
    // transform, phase, and one of three material states.
    vk::Mesh knot = vk::Mesh::makeTorusKnot(engine.context(), 1.25f, 0.30f, 2, 3, 192, 24);
    const math::vec3 latticeColors[] = {
        math::vec3(0.10f, 0.90f, 1.00f),
        math::vec3(0.55f, 0.35f, 1.00f),
        math::vec3(1.00f, 0.25f, 0.60f),
    };
    std::vector<MaterialHandle> knotMaterials;
    knotMaterials.reserve(std::size(latticeColors));
    for (const math::vec3& color : latticeColors) {
        pbr::Material material{};
        material.baseColorFactor = math::vec4(color, 1.0f);
        material.metallic = 0.78f;
        material.roughness = 0.24f;
        material.clearcoatFactor = 0.75f;
        material.clearcoatRoughnessFactor = 0.08f;
        knotMaterials.push_back(engine.materials()->createMaterial(material));
    }

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.025f, 0.035f, 0.085f);
    atmo.zenithTint = math::vec3(0.004f, 0.006f, 0.020f);
    atmo.worldRadiance = 0.35f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = glm::normalize(math::vec3(-0.5f, -0.8f, 1.0f));
    reg.slots[0].color = math::vec3(0.55f, 0.78f, 1.0f);
    reg.slots[0].radiance = 4.0f;
    engine.setLights(reg);

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        Camera cam{
            .eye = math::vec3(0.0f, 0.4f, 16.0f),
            .target = math::vec3(0.0f, 0.0f, 0.0f),
            .fovYRad = math::radians(52.0f),
        };

        engine.runFrame(cam, [&](Drawable& draw) {
            for (int row = 0; row < kLatticeRows; ++row) {
                for (int column = 0; column < kLatticeColumns; ++column) {
                    const int index = row * kLatticeColumns + column;
                    const float phase = 0.71f * static_cast<float>(column)
                                      + 1.13f * static_cast<float>(row);
                    const float x = (static_cast<float>(column) - 3.0f) * 2.85f;
                    const float y = (1.0f - static_cast<float>(row)) * 2.75f;
                    const float z = 0.28f * std::sin(static_cast<float>(t) * 0.8f + phase);

                    math::mat4 model = glm::translate(math::mat4(1.0f), math::vec3(x, y, z));
                    model = glm::rotate(model, static_cast<float>(t) * (0.45f + 0.035f * index) + phase,
                                        glm::normalize(math::vec3(0.2f, 1.0f, 0.15f)));
                    model = glm::rotate(model, static_cast<float>(t) * (0.28f + 0.02f * (index % 5)),
                                        glm::normalize(math::vec3(1.0f, 0.1f, 0.25f)));
                    model = glm::scale(model, math::vec3(0.78f));
                    draw.draw(knot, knotMaterials[static_cast<std::size_t>(index) % knotMaterials.size()], model);
                }
            }

            draw.drawText("Q-BIT LATTICE  |  7 x 3 TORUS-KNOT CELLS  |  Q: QUIT",
                          math::vec2(28.0f, 28.0f), 24.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx torus_knot demo] fatal: %s\n", e.what());
    return 1;
}
