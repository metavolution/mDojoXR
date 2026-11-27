// demo/spheres/main.cpp — Phase 2.6 PBR sphere grid via Drawable::drawInstanced.
//
// The canonical "is your PBR right?" eyeball test, now rendered in ONE
// indexed draw call instead of 25:
//
//   rows  ↑  metallic  0.0 → 1.0   (per-instance pbrOverride.x)
//   cols  →  roughness 0.05 → 1.0  (per-instance pbrOverride.y)
//
// What you should see (same as before — the per-instance metallic/roughness
// override path runs identical lobe math to the per-material path):
//   * top-left:    rough dielectric → flat, mostly diffuse
//   * top-right:   smooth dielectric → bright pinpoint specular
//   * bottom-left: rough metal      → diffuse-looking, tinted
//   * bottom-right: smooth metal    → mirror-like, taking on the sky tint
//
// What changed under the hood:
//   * 25 material UBOs + 25 vkCmdBindDescriptorSets+vkCmdPushConstants+
//     vkCmdDrawIndexed → 1 material UBO + 1 vkCmdDrawIndexed(instances=25).
//   * Per-cell metallic + roughness ride on a 96-byte InstanceData entry
//     (model + tint + pbrOverride) packed into the engine's per-frame
//     instance arena.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"

using namespace mgfx;

namespace {
constexpr std::uint32_t kRows = 5;     // metallic axis
constexpr std::uint32_t kCols = 5;     // roughness axis
constexpr std::uint32_t kCells = kRows * kCols;
}  // namespace

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — phase 2.6 PBR sphere grid (instanced)",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, Engine::Config{
        .validateShaderContract  = true,
#ifdef MGFX_DEMO_SHADER_DIR
        .shaderSourceDir         = MGFX_DEMO_SHADER_DIR,
#endif
    });

    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(),
                                            /*radius*/0.42f,
                                            /*meridians*/48, /*parallels*/24);

    // Soft, neutral environment so the metallic tint shows true colour.
    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.78f, 0.84f, 0.95f);
    atmo.zenithTint    = math::vec3(0.20f, 0.30f, 0.55f);
    atmo.worldRadiance = 0.55f;
    atmo.pulse         = 0.0f;
    engine.setAtmosphere(atmo);

    // Two directional lights so we get clean specular highlights, plus a
    // tight shadow-casting spot front-and-up to exercise the Phase 3.2
    // multi-light shadow atlas. The spot's frustum covers the sphere grid
    // so adjacent spheres cast onto each other where the cone overlaps.
    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind     = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3( 0.4f, -1.0f, -0.4f);
    reg.slots[0].color    = math::vec3(1.0f, 0.96f, 0.88f);
    reg.slots[0].radiance = 4.0f;
    reg.slots[1].kind     = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = math::vec3(-0.4f, -0.6f,  0.5f);
    reg.slots[1].color    = math::vec3(0.55f, 0.70f, 1.0f);
    reg.slots[1].radiance = 1.5f;

    // Spot: positioned above-and-front, aimed at the grid origin.
    // FoV (2× outerCone) covers the ±2.5 m grid extent at ~5 m distance.
    reg.slots[2].kind                = pbr::LightKind::Spot;
    reg.slots[2].positionOrDirection = math::vec3( 0.0f,  3.5f, 4.5f);
    reg.slots[2].spotDirection       = glm::normalize(
        math::vec3(0.0f, -3.5f, -4.5f));
    reg.slots[2].innerConeRadians    = math::radians(18.0f);
    reg.slots[2].outerConeRadians    = math::radians(28.0f);
    reg.slots[2].rangeMeters         = 12.0f;
    reg.slots[2].falloffExponent     = 2.0f;
    reg.slots[2].color               = math::vec3(1.0f, 0.92f, 0.78f);
    reg.slots[2].radiance            = 24.0f;
    reg.slots[2].castsShadow         = true;
    engine.setLights(reg);

    // ONE white material; metallic + roughness are driven per-instance.
    pbr::Material mtl{};
    mtl.baseColorFactor = math::vec4(1.0f);
    mtl.metallic        = 0.0f;       // overridden per instance
    mtl.roughness       = 0.5f;       // overridden per instance
    const MaterialHandle h = engine.materials()->createMaterial(mtl);

    // Pre-build the instance grid once. The arena is per-frame, but the
    // *contents* are deterministic — re-uploading the same data each frame
    // is cheap (HostVisible memcpy) and lets the demo stay obvious.
    constexpr float spacing = 1.0f;
    const float xOff = -spacing * 0.5f * float(kCols - 1);
    const float yOff = -spacing * 0.5f * float(kRows - 1);
    std::vector<vk::InstanceData> instances;
    instances.reserve(kCells);
    for (std::uint32_t row = 0; row < kRows; ++row) {
        const float metallic  = float(row) / float(kRows - 1);
        for (std::uint32_t col = 0; col < kCols; ++col) {
            const float roughness = 0.05f + 0.95f * float(col) / float(kCols - 1);
            vk::InstanceData inst{};
            inst.model         = glm::translate(math::mat4(1.0f),
                                  math::vec3(xOff + spacing * float(col),
                                              yOff + spacing * float(row),
                                              0.0f));
            inst.baseColorTint = math::vec4(1.0f);
            inst.pbrOverride   = math::vec4(metallic, roughness, 0.0f, 0.0f);
            instances.push_back(inst);
        }
    }

    Camera cam{
        .eye      = math::vec3(0.0f, 0.0f, 5.5f),
        .target   = math::vec3(0.0f),
        .fovYRad  = math::radians(45.0f),
    };

    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        engine.runFrame(cam, [&](Drawable& draw) {
            draw.drawInstanced(sphere, h, instances);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx spheres demo] fatal: %s\n", e.what());
    return 1;
}
