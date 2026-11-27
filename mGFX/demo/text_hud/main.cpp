// demo/text_hud/main.cpp — Phase 3.3 text overlay demo.
//
// Spinning PBR cube + a live FPS / frame-time HUD rendered through the new
// `Drawable::drawText` overlay. Demonstrates the canonical layering:
//
//   shadow → HDR scene → tonemap → text overlay
//
// The font path defaults to a system DejaVuSansMono (set in CMake), but you
// can pass any TTF on argv[1] at runtime — handy for sanity-checking the
// atlas baker against different faces.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"

using namespace mgfx;

namespace {

// Format a number into a fixed-precision string without iostreams' formatting
// bloat. The HUD only needs single-digit precision and won't show >9999 FPS,
// so a 64-byte stack buffer is plenty.
std::string formatHud(double fps, double frameMs) {
    char buf[128];
    std::snprintf(buf, sizeof(buf),
                   "mGFX  %5.1f fps   %.2f ms",
                   fps, frameMs);
    return buf;
}

}  // namespace

int main(int argc, char** argv) try {
    const char* fontPath =
#ifdef MGFX_DEMO_FONT_PATH
        MGFX_DEMO_FONT_PATH;
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";
#endif
    if (argc > 1) fontPath = argv[1];

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — Phase 3.3 text HUD",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, Engine::Config{
        .text = {
            .maxTextGlyphsPerFrame   = 4096,
            .fontPath                = fontPath,
            .fontPixelHeight         = 28.0f,
            .fontAtlasSize           = 512,
        },
        .validateShaderContract  = true,
#ifdef MGFX_DEMO_SHADER_DIR
        .shaderSourceDir         = MGFX_DEMO_SHADER_DIR,
#endif
    });

    vk::Mesh cube = vk::Mesh::makeCube(engine.context());

    pbr::Material mtl{};
    mtl.baseColorFactor = math::vec4(0.85f, 0.55f, 0.20f, 1.0f);
    mtl.metallic        = 0.4f;
    mtl.roughness       = 0.35f;
    const MaterialHandle h = engine.materials()->createMaterial(mtl);

    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.15f, 0.25f, 0.55f);
    atmo.zenithTint    = math::vec3(0.04f, 0.06f, 0.12f);
    atmo.worldRadiance = 0.6f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind     = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(0.4f, -1.0f, -0.4f);
    reg.slots[0].color    = math::vec3(1.0f, 0.95f, 0.85f);
    reg.slots[0].radiance = 4.0f;
    engine.setLights(reg);

    Camera cam{
        .eye      = math::vec3(0.0f, 1.5f, 4.5f),
        .target   = math::vec3(0.0f),
        .fovYRad  = math::radians(50.0f),
    };

    using clock = std::chrono::steady_clock;
    auto prev   = clock::now();
    auto start  = prev;
    // Exponential moving average of frame time for a stable HUD readout.
    double emaFrameSec = 1.0 / 60.0;
    constexpr double kEmaAlpha = 0.1;

    while (!ctx.shouldClose()) {
        ctx.pollEvents();

        const auto now    = clock::now();
        const double dt   = std::chrono::duration<double>(now - prev).count();
        prev              = now;
        emaFrameSec       = kEmaAlpha * dt + (1.0 - kEmaAlpha) * emaFrameSec;
        const double t    = std::chrono::duration<double>(now - start).count();
        const double fps  = (emaFrameSec > 1e-6) ? (1.0 / emaFrameSec) : 0.0;
        const double frameMs = emaFrameSec * 1000.0;

        engine.runFrame(cam, [&](Drawable& draw) {
            math::mat4 M(1.0f);
            M = glm::rotate(M, float(t) * 0.7f, math::vec3(0, 1, 0));
            M = glm::rotate(M, float(t) * 0.3f, math::vec3(1, 0, 0));
            draw.draw(cube, h, M);

            // HUD: top-left FPS line + a centred title.
            const auto hud = formatHud(fps, frameMs);
            draw.drawText(hud, math::vec2(16.0f, 12.0f),
                          /*pxSize*/24.0f,
                          math::vec4(1.0f, 1.0f, 1.0f, 1.0f));

            // Atlas metrics readout — exercises ascent/lineHeight accessors.
            char sub[96];
            std::snprintf(sub, sizeof(sub),
                          "atlas %upx  ascent %.1f  line %.1f",
                          512u, engine.textAscent(), engine.textLineHeight());
            draw.drawText(sub, math::vec2(16.0f, 44.0f),
                          /*pxSize*/16.0f,
                          math::vec4(0.7f, 0.85f, 1.0f, 1.0f));

            // Multi-line block — exercises '\n' handling and per-call color.
            draw.drawText("Phase 3.3\ntext overlay",
                          math::vec2(16.0f, 80.0f),
                          /*pxSize*/22.0f,
                          math::vec4(1.0f, 0.85f, 0.55f, 1.0f));
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx text_hud] fatal: %s\n", e.what());
    return 1;
}
