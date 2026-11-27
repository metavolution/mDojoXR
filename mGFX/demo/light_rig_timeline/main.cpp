// demo/light_rig_timeline/main.cpp — exercise the Engine's LightRigTimeline driver.
//
// What this validates at runtime
// ──────────────────────────────
// The slice landed on 2026-05-16 added a thin Engine façade over
// `pbr::LightRigTimeline`:
//
//   void setLightRigTimeline(timeline, cycleSeconds);
//   void clearLightRigTimeline();
//   void advanceLightRigTime(dt);     // fmod-wrap accumulator → setLights()
//
// Its P11 test pins the state-machine math against a stand-in DriverModel.
// This demo exercises the real path: install a 4-keyframe day-arc on the
// Engine, call advanceLightRigTime() each frame, watch the cube be lit by
// the live blend.
//
// Scene: same single cube as engine_minimal/main.cpp, deliberately. The
// only difference is the lighting *authority* — instead of one manual
// setLights() call, the LightRigTimeline owns the lights for the whole
// run. Per the Engine's MUTUAL EXCLUSIVITY contract, we never call
// setLights() ourselves once the timeline is installed.
//
// Cycle: 12 s wall-clock so the dawn → noon → dusk → night arc is fully
// observable inside a short demo run. The keyframes use the same
// normalised [0,1] convention as the LightRigTimeline.h header example.
//

#include <cmath>
#include <cstdio>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"
#include "mgfx/Director.h"
#include "mgfx/pbr/LightRig.h"            // rig::daytimeSun, rig::moonlitNight
#include "mgfx/pbr/LightRigTimeline.h"

using namespace mgfx;

namespace {

// Day-arc preset: night → dawn → noon → dusk, normalised [0,1] cycleSpan.
// SmoothStep on every segment so each transition eases in and out — the
// arc never "snaps" between rigs, which is the whole point of a Timeline
// over manual setLights() calls.
pbr::LightRigTimeline buildDayArc() {
    const math::vec3 dawnDir = glm::normalize(math::vec3(-0.8f, -0.3f, -0.5f));
    const math::vec3 noonDir = glm::normalize(math::vec3(-0.2f, -0.95f, -0.2f));
    const math::vec3 duskDir = glm::normalize(math::vec3( 0.8f, -0.35f, -0.4f));

    pbr::LightRigTimeline arc;
    arc.add(0.00f, pbr::rig::moonlitNight(),       pbr::EaseCurve::SmoothStep, "night");
    arc.add(0.25f, pbr::rig::daytimeSun(dawnDir),  pbr::EaseCurve::SmoothStep, "dawn");
    arc.add(0.50f, pbr::rig::daytimeSun(noonDir),  pbr::EaseCurve::SmoothStep, "noon");
    arc.add(0.75f, pbr::rig::daytimeSun(duskDir),  pbr::EaseCurve::SmoothStep, "dusk");
    arc.setCycleSpan(1.0f);
    arc.setLoopMode(pbr::TimelineLoopMode::Cyclic);
    return arc;
}

}  // namespace

int main() try {
    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — LightRigTimeline driver demo",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, Engine::Config{
        .validateShaderContract  = true,
#ifdef MGFX_DEMO_SHADER_DIR
        .shaderSourceDir         = MGFX_DEMO_SHADER_DIR,
#endif
    });

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());

    pbr::Material mtl{};
    mtl.baseColorFactor = math::vec4(0.85f, 0.82f, 0.78f, 1.0f);
    mtl.metallic        = 0.05f;
    mtl.roughness       = 0.55f;
    const MaterialHandle h = engine.materials()->createMaterial(mtl);

    // Atmosphere is static here — we are showcasing the *light* arc, not the
    // sky arc. (SkySchedule is its own driver and composes orthogonally.)
    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.55f, 0.45f, 0.35f);
    atmo.zenithTint    = math::vec3(0.15f, 0.18f, 0.28f);
    atmo.worldRadiance = 0.4f;
    engine.setAtmosphere(atmo);

    // Install the day-arc timeline on the Director. From this point on, every
    // frame's lights come from `advanceLightRigTime()` below — we never
    // touch setLights() directly, per the MUTUAL EXCLUSIVITY contract.
    Director director(engine);
    constexpr float kCycleSeconds = 12.0f;
    director.setLightRigTimeline(buildDayArc(), kCycleSeconds);

    Camera cam{
        .eye      = math::vec3(0.0f, 1.5f, 4.5f),
        .target   = math::vec3(0.0f),
        .fovYRad  = math::radians(50.0f),
    };

    constexpr double kDt = 1.0 / 60.0;
    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += kDt;

        // Single call drives the entire lighting rig: fmod-wraps the
        // accumulator, samples the timeline, pushes the blended rig.
        director.advanceLightRigTime(static_cast<float>(kDt));

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 M = math::mat4(1.0f);
            M = glm::rotate(M, float(t) * 0.5f, math::vec3(0, 1, 0));
            draw.draw(cube, h, M);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx light_rig_timeline demo] fatal: %s\n", e.what());
    return 1;
}
