// demo/procedural_grid/main.cpp — 4×4 escalating-complexity material grid.
//
// ─── PURPOSE ──────────────────────────────────────────────────────────────
// All sixteen objects are *engine-procedural* — meshes built at runtime via
// `vk::Mesh::makeSphere/Cube/Cylinder/makeBottle`, materials authored in
// host code with no asset loading at all. The grid runs cleanly on a fresh
// checkout with zero data dependencies beyond the shaders.
//
// The four rows escalate in render-feature dependency, on purpose, so the
// AAA-style toggle architecture (`include/mgfx/RenderQuality.h`) is observable
// at a glance:
//
//   Row 0 (top)    — opaque PBR plastics                   visible at every tier
//   Row 1          — pure metals, varied roughness          visible at every tier
//   Row 2          — translucent (alpha-blend)              dropped at Basic (translucent off)
//   Row 3 (bottom) — refractive + emissive                  dropped at Basic; needs IoR + bloom
//
// What you should *see* per tier:
//
//   --quality=basic    rows 0+1 only. The bottom half of the grid is empty —
//                      that is the architecture working: drawTranslucent /
//                      Material.ior > 1 / emissive bloom each silently drop
//                      when their gate is off, so the application code stays
//                      unchanged and the engine fans the toggles out.
//   --quality=standard rows 0+1+2 visible; row 3 visible but without bloom
//                      halos and without refraction distortion (those are
//                      Ultra-only by default — flip them in with
//                      `--refraction --bloom` on top of standard).
//   --quality=ultra    all 16 cells light up. Refractive cubes bend the
//                      background; emissive crystal blooms; metals glint
//                      under the analytical-sky IBL.
//
// CLI is the canonical mGFX RenderQuality grammar — every per-feature flag
// from RenderQuality.h is reachable here:
//
//   ./mgfx_demo_procedural_grid --quality=basic
//   ./mgfx_demo_procedural_grid --quality=ultra
//   ./mgfx_demo_procedural_grid --no-refraction
//   ./mgfx_demo_procedural_grid --quality=standard --refraction --bloom

#include <array>
#include <cstdio>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"

using namespace mgfx;

namespace {

// 4×4 grid placement. Row 0 is the visual top row (largest +y); col 0 is
// the visual left column (smallest +x). All cells share z = -0.5 — the
// camera tilts slightly down so the top row reads cleanly above the legend
// banner.
math::vec3 cellPosition(int row, int col) {
    constexpr float spacing = 1.30f;
    const float xStart = -1.5f * spacing;                    // col 0  →  -1.95
    const float yStart = +1.5f * spacing + 0.10f;            // row 0  →  +2.05
    return math::vec3(xStart + static_cast<float>(col) * spacing,
                       yStart - static_cast<float>(row) * spacing,
                       -0.5f);
}

math::mat4 cellTransform(int row, int col, float meshScale = 1.0f) {
    auto m = glm::translate(math::mat4(1.0f), cellPosition(row, col));
    if (meshScale != 1.0f) {
        m = glm::scale(m, math::vec3(meshScale));
    }
    return m;
}

}  // namespace

int main(int argc, const char** argv) try {
    // ─── 1. Resolve render quality ─────────────────────────────────────────
    // Default to High — shadows + bloom + translucent + 4096 shadow map,
    // but the Ultra-only advanced toggles (AO/SSR/Volumetric/Refraction/
    // Vignette/FXAA) stay OFF unless requested. Lets the demo render
    // cleanly on a wide range of GPUs out of the box; `--quality=ultra`
    // lights up rows 3's refraction + emissive-bloom showcase, and
    // `--quality=basic` is the explicit way to see Row 2/3 degrade.
    RenderQuality quality = RenderQuality::high();
    const auto qualityParse = quality.parseFromArgvDetailed(argc, argv);
    if (!qualityParse.success) {
        std::fprintf(stderr, "Render quality: %s\n", qualityParse.diagnostic.message.c_str());
        return 2;
    }

    Engine::Config cfg{};
    cfg.quality                  = quality;
    cfg;
    cfg.validateShaderContract   = true;
    // windowWidth/windowHeight inherit Engine::Config defaults (2560×1440).
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir          = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath                 = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight          = 20.0f;
#endif

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, cfg);

    // ─── 2. Procedural meshes (built once, reused across cells) ───────────
    vk::Mesh sphere   = vk::Mesh::makeSphere(engine.context(),
                                              /*radius*/0.40f,
                                              /*meridians*/64, /*parallels*/32);
    vk::Mesh cube     = vk::Mesh::makeCube(engine.context());      // ±1 → scale 0.40
    vk::Mesh cylinder = vk::Mesh::makeCylinder(engine.context(),
                                                /*radius*/0.32f,
                                                /*height*/0.80f,
                                                /*radialSegments*/48);
    vk::Mesh bottle   = vk::Mesh::makeBottle(engine.context(),
                                              /*bodyR*/0.32f,
                                              /*neckR*/0.11f,
                                              /*height*/1.00f,
                                              /*radialSegments*/48);

    // ─── 3. Atmosphere + lights ───────────────────────────────────────────
    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.18f, 0.21f, 0.27f);
    atmo.zenithTint    = math::vec3(0.05f, 0.07f, 0.13f);
    atmo.worldRadiance = 0.40f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind                = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(-0.45f, -0.85f, -0.35f);
    reg.slots[0].color               = math::vec3(1.0f, 0.97f, 0.90f);
    reg.slots[0].radiance            = 2.6f;
    reg.slots[0].castsShadow         = true;
    reg.slots[1].kind                = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = math::vec3(0.55f, -0.20f, 0.55f);
    reg.slots[1].color               = math::vec3(0.55f, 0.72f, 1.00f);
    reg.slots[1].radiance            = 0.8f;
    engine.setLights(reg);

    // ─── 4. Materials ─────────────────────────────────────────────────────
    // Each row is a thematic family. Row 3 deliberately authors `ior > 1.001`
    // and emissive factors so it activates the full Ultra-tier feature set
    // (refraction + bloom). Row 2 leaves ior at default 1.0 so it is pure
    // alpha-blend translucency without IoR distortion.
    using H = MaterialHandle;

    // ── Row 0 — opaque PBR (plastic family)
    pbr::Material r0c0{};                      // matte white
    r0c0.baseColorFactor = math::vec4(0.92f, 0.92f, 0.93f, 1.0f);
    r0c0.metallic = 0.00f; r0c0.roughness = 0.92f;
    pbr::Material r0c1{};                      // wood-tinted matte
    r0c1.baseColorFactor = math::vec4(0.55f, 0.32f, 0.15f, 1.0f);
    r0c1.metallic = 0.00f; r0c1.roughness = 0.85f;
    pbr::Material r0c2{};                      // glossy red
    r0c2.baseColorFactor = math::vec4(0.86f, 0.16f, 0.10f, 1.0f);
    r0c2.metallic = 0.00f; r0c2.roughness = 0.22f;
    pbr::Material r0c3{};                      // glossy black
    r0c3.baseColorFactor = math::vec4(0.04f, 0.04f, 0.06f, 1.0f);
    r0c3.metallic = 0.00f; r0c3.roughness = 0.10f;

    // ── Row 1 — metals (cubes for clearer specular reads)
    pbr::Material r1c0{};                      // brushed aluminum
    r1c0.baseColorFactor = math::vec4(0.92f, 0.92f, 0.94f, 1.0f);
    r1c0.metallic = 1.00f; r1c0.roughness = 0.45f;
    pbr::Material r1c1{};                      // polished silver
    r1c1.baseColorFactor = math::vec4(0.97f, 0.97f, 0.97f, 1.0f);
    r1c1.metallic = 1.00f; r1c1.roughness = 0.10f;
    pbr::Material r1c2{};                      // polished gold
    r1c2.baseColorFactor = math::vec4(1.00f, 0.78f, 0.31f, 1.0f);
    r1c2.metallic = 1.00f; r1c2.roughness = 0.18f;
    pbr::Material r1c3{};                      // rough copper
    r1c3.baseColorFactor = math::vec4(0.95f, 0.64f, 0.54f, 1.0f);
    r1c3.metallic = 1.00f; r1c3.roughness = 0.50f;

    // ── Row 2 — translucent (alpha-blend, no IoR)
    pbr::Material r2c0{};                      // tinted blue glass
    r2c0.baseColorFactor = math::vec4(0.55f, 0.75f, 1.00f, 0.40f);
    r2c0.metallic = 0.00f; r2c0.roughness = 0.10f;
    pbr::Material r2c1{};                      // clear light glass
    r2c1.baseColorFactor = math::vec4(0.92f, 0.96f, 1.00f, 0.30f);
    r2c1.metallic = 0.00f; r2c1.roughness = 0.05f;
    pbr::Material r2c2{};                      // frosted glass
    r2c2.baseColorFactor = math::vec4(0.85f, 0.88f, 0.92f, 0.55f);
    r2c2.metallic = 0.00f; r2c2.roughness = 0.65f;
    pbr::Material r2c3{};                      // tinted amber plastic
    r2c3.baseColorFactor = math::vec4(0.92f, 0.55f, 0.20f, 0.50f);
    r2c3.metallic = 0.00f; r2c3.roughness = 0.30f;

    // ── Row 3 — refractive + emissive (the showcase row)
    pbr::Material r3c0{};                      // clear glass cube  — ior 1.50
    r3c0.baseColorFactor = math::vec4(0.96f, 0.98f, 1.00f, 0.20f);
    r3c0.metallic = 0.00f; r3c0.roughness = 0.05f; r3c0.ior = 1.50f;
    pbr::Material r3c1{};                      // ice cube          — ior 1.31
    r3c1.baseColorFactor = math::vec4(0.86f, 0.94f, 1.00f, 0.35f);
    r3c1.metallic = 0.00f; r3c1.roughness = 0.18f; r3c1.ior = 1.31f;
    pbr::Material r3c2{};                      // water bottle      — ior 1.33
    r3c2.baseColorFactor = math::vec4(0.80f, 0.92f, 1.00f, 0.22f);
    r3c2.metallic = 0.00f; r3c2.roughness = 0.08f; r3c2.ior = 1.33f;
    pbr::Material r3c3{};                      // emissive crystal — bloom + ior 1.55
    r3c3.baseColorFactor = math::vec4(0.40f, 0.20f, 0.55f, 0.50f);
    r3c3.emissiveFactor  = math::vec3(2.5f, 0.8f, 4.0f);
    r3c3.emissiveStrength = 1.0f;
    r3c3.metallic = 0.00f; r3c3.roughness = 0.08f; r3c3.ior = 1.55f;

    const std::array<H, 16> handles = {
        engine.materials()->createMaterial(r0c0), engine.materials()->createMaterial(r0c1),
        engine.materials()->createMaterial(r0c2), engine.materials()->createMaterial(r0c3),
        engine.materials()->createMaterial(r1c0), engine.materials()->createMaterial(r1c1),
        engine.materials()->createMaterial(r1c2), engine.materials()->createMaterial(r1c3),
        engine.materials()->createMaterial(r2c0), engine.materials()->createMaterial(r2c1),
        engine.materials()->createMaterial(r2c2), engine.materials()->createMaterial(r2c3),
        engine.materials()->createMaterial(r3c0), engine.materials()->createMaterial(r3c1),
        engine.materials()->createMaterial(r3c2), engine.materials()->createMaterial(r3c3),
    };

    // ─── 5. Camera + legend ──────────────────────────────────────────────
    Camera cam{
        .eye      = math::vec3(0.0f, 0.20f, 6.0f),
        .target   = math::vec3(0.0f, 0.10f, 0.0f),
        .fovYRad  = math::radians(48.0f),
    };

    const std::string legend =
        std::string("RenderQuality: ") + qualityTierName(quality.tier) + "\n"
        "Row 0 (opaque PBR):   matte / wood / red gloss / black gloss\n"
        "Row 1 (metals):       aluminum / silver / gold / copper\n"
        "Row 2 (translucent):  blue tint / clear / frosted / amber\n"
        "Row 3 (refractive):   glass cube / ice / water bottle / crystal";

    // ─── 6. Render loop ──────────────────────────────────────────────────
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        engine.runFrame(cam, [&](Drawable& draw) {
            // Row 0 — opaque PBR plastics (spheres).
            for (int c = 0; c < 4; ++c) {
                draw.draw(sphere, handles[0 * 4 + c], cellTransform(0, c));
            }
            // Row 1 — metals (cubes scaled to ~0.80 side length to match the
            // sphere visual footprint; cube is built at ±1 so 0.40 = 0.80 side).
            for (int c = 0; c < 4; ++c) {
                draw.draw(cube, handles[1 * 4 + c], cellTransform(1, c, 0.40f));
            }
            // Row 2 — translucent variants (spheres). Painter's algorithm:
            // these are at z = -0.5, all the same depth → record left-to-right
            // is a stable order regardless of camera. Silently drops on Basic.
            for (int c = 0; c < 4; ++c) {
                draw.drawTranslucent(sphere, handles[2 * 4 + c],
                                      cellTransform(2, c));
            }
            // Row 3 — refractive + emissive (mixed shapes). Each cell is at
            // a different depth offset to discourage Z-fighting in the
            // translucent bucket.
            //   col 0: clear glass cube
            draw.drawTranslucent(cube,     handles[3 * 4 + 0], cellTransform(3, 0, 0.40f));
            //   col 1: ice cube (slightly wider)
            draw.drawTranslucent(cube,     handles[3 * 4 + 1], cellTransform(3, 1, 0.42f));
            //   col 2: water bottle (use makeBottle, scaled to fit cell)
            draw.drawTranslucent(bottle,   handles[3 * 4 + 2], cellTransform(3, 2, 0.55f));
            //   col 3: emissive crystal (sphere)
            draw.drawTranslucent(sphere,   handles[3 * 4 + 3], cellTransform(3, 3));

            // Top-left legend. drawText silently no-ops when textOverlay is
            // off, so this stays a single call regardless of tier.
            draw.drawText(legend, math::vec2(16.0f, 14.0f), 18.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx procedural_grid demo] fatal: %s\n", e.what());
    return 1;
}
