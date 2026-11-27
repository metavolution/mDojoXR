// demo/bloom_glass/main.cpp — Phase 3.0 slice D bloom + translucent demo.
//
// Smallest possible scene that exercises the full Phase 3.0 frame stack:
//   * opaque emissive spheres (HDR > threshold → bright pass extracts them
//     into the bloom mip chain → a soft glow halo composites back at the
//     tonemap pass)
//   * a translucent glass sphere directly in front of one emissive source
//     so you can see the alpha-blended layer correctly painting over the
//     bloom-bright background (the engine plays opaque before translucent
//     within the same dynamic-render pass; bloom samples the resolved
//     opaque colour buffer)
//   * an opaque white reference sphere off to the side so you can A/B the
//     halo against a non-emissive surface
//
// Use this to eyeball:
//   1. The emissive spheres should have a soft RGB-tinted halo around them
//      that smoothly extends past their geometry — that's the bloom mip
//      chain doing its job. Toggle `bloomEnabled = false` (rebuild) to
//      confirm the halo disappears entirely.
//   2. The glass sphere should still be visible in front of the bloom-
//      bright sphere, with the bright sphere showing through (alpha 0.35)
//      — that's slice A + C's translucent bucket playing nicely with the
//      bloom-extended HDR.
//   3. The white reference sphere should NOT bloom — its lit luminance
//      stays under the threshold of 1.0 with the engine's default
//      exposure of 1.0, so the bright-pass clamps it to black.
//
// `bloomThreshold` / `bloomStrength` / `bloomIntensity` are exposed via
// Engine::setBloom* — flip them at runtime to taste. The defaults
// (threshold 1.0, strength 0.05, intensity 1.0) read as a calm
// photographic glow.

#include <cmath>
#include <cstdio>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"

using namespace mgfx;

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — phase 3.0 slice D bloom + glass",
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
                                            /*radius*/0.45f,
                                            /*meridians*/64, /*parallels*/32);

    // Cool, dim atmosphere so the emissive spheres dominate the HDR
    // signal — that's how you make the bloom unambiguously read as
    // emission rather than reflection of a strong key light.
    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.10f, 0.14f, 0.22f);
    atmo.zenithTint    = math::vec3(0.04f, 0.06f, 0.12f);
    atmo.worldRadiance = 0.20f;
    atmo.pulse         = 0.0f;
    engine.setAtmosphere(atmo);

    // One soft directional + one cool fill — kept low-radiance on purpose
    // so the lit reference sphere sits well below the bloom threshold.
    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind     = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(0.4f, -1.0f, -0.4f);
    reg.slots[0].color    = math::vec3(1.0f, 0.95f, 0.85f);
    reg.slots[0].radiance = 1.4f;
    reg.slots[1].kind     = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = math::vec3(-0.5f, -0.3f, 0.6f);
    reg.slots[1].color    = math::vec3(0.55f, 0.70f, 1.0f);
    reg.slots[1].radiance = 0.6f;
    engine.setLights(reg);

    // ─── Materials ────────────────────────────────────────────────────────
    // Three emissive, one translucent glass, one opaque reference. The
    // emissive factor is in linear HDR units; values >> 1 drive the
    // bright-pass extract well above the engine's default 1.0 threshold.
    pbr::Material emitWarm{};
    emitWarm.baseColorFactor   = math::vec4(0.05f, 0.02f, 0.0f, 1.0f);
    emitWarm.emissiveFactor    = math::vec3(6.0f, 1.3f, 0.4f);
    emitWarm.emissiveStrength  = 1.0f;
    emitWarm.metallic          = 0.0f;
    emitWarm.roughness         = 0.6f;
    const auto hWarm = engine.materials()->createMaterial(emitWarm);

    pbr::Material emitCool{};
    emitCool.baseColorFactor   = math::vec4(0.0f, 0.02f, 0.05f, 1.0f);
    emitCool.emissiveFactor    = math::vec3(0.4f, 1.3f, 6.0f);
    emitCool.emissiveStrength  = 1.0f;
    emitCool.metallic          = 0.0f;
    emitCool.roughness         = 0.6f;
    const auto hCool = engine.materials()->createMaterial(emitCool);

    pbr::Material emitBright{};
    emitBright.baseColorFactor   = math::vec4(0.05f, 0.05f, 0.05f, 1.0f);
    emitBright.emissiveFactor    = math::vec3(8.0f);     // strong white halo
    emitBright.emissiveStrength  = 1.0f;
    emitBright.metallic          = 0.0f;
    emitBright.roughness         = 0.7f;
    const auto hBright = engine.materials()->createMaterial(emitBright);

    // Glass — alpha encoded directly in baseColorFactor.w; mesh.frag
    // outputs that alpha and the engine's translucent pipeline does
    // SRC_ALPHA / ONE_MINUS_SRC_ALPHA blending against the resolved
    // opaque colour.
    pbr::Material glass{};
    glass.baseColorFactor    = math::vec4(0.85f, 0.92f, 1.0f, 0.35f);
    glass.metallic           = 0.0f;
    glass.roughness          = 0.05f;   // smooth → tight specular highlight
    const auto hGlass = engine.materials()->createMaterial(glass);

    pbr::Material reference{};
    reference.baseColorFactor = math::vec4(0.80f, 0.80f, 0.82f, 1.0f);
    reference.metallic        = 0.05f;
    reference.roughness       = 0.5f;
    const auto hRef = engine.materials()->createMaterial(reference);

    Camera cam{
        .eye      = math::vec3(0.0f, 0.6f, 4.5f),
        .target   = math::vec3(0.0f, 0.0f, 0.0f),
        .fovYRad  = math::radians(45.0f),
    };

    // Static scene layout. We use plain `draw` / `drawTranslucent` (not
    // instanced) for clarity — the demo is meant to be read top-to-bottom.
    auto translate = [](float x, float y, float z) {
        return glm::translate(math::mat4(1.0f), math::vec3(x, y, z));
    };

    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        engine.runFrame(cam, [&](Drawable& draw) {
            // Back row: three emissive spheres, evenly spaced. These are
            // the bloom-source specimens — a warm, a cool, and a strongly-
            // bright white.
            draw.draw(sphere, hWarm,   translate(-1.6f, 0.0f, -0.5f));
            draw.draw(sphere, hCool,   translate( 0.0f, 0.0f, -0.5f));
            draw.draw(sphere, hBright, translate( 1.6f, 0.0f, -0.5f));

            // Reference sphere off-axis so the bloom halo can't swallow it.
            draw.draw(sphere, hRef,    translate(-2.7f, 0.0f,  0.4f));

            // Front: a single glass sphere directly in front of the
            // strong-bright source. The painter's-algorithm caveat
            // applies — only one translucent layer, so depth ordering
            // takes care of itself.
            draw.drawTranslucent(sphere, hGlass,
                                  translate(1.6f, 0.0f, 0.6f));
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx bloom_glass demo] fatal: %s\n", e.what());
    return 1;
}
