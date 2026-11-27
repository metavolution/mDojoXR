// demo/translucent_grid/main.cpp — 4×4 escalating-complexity translucent /
// transmissive material grid.
//
// ─── PURPOSE ──────────────────────────────────────────────────────────────
// A sibling to `mgfx_demo_procedural_grid` that drops the opaque-PBR rows
// and dedicates all sixteen cells to *translucent* phenomena. Where the
// procedural-grid demo's translucent showcase is squeezed into row 3, this
// demo gives every aspect of the transmission/refraction pipeline its own
// row, in escalating complexity:
//
//   Row 0 — alpha-blend only             transmission = 0, IoR = 1
//                                        the "no-refraction baseline".
//                                        Visible at Standard and above.
//
//   Row 1 — pure IoR refraction          transmission = 1, neutral tint,
//                                        default thickness; cubes show
//                                        straight-edge distortion clearly.
//                                        Active only when refraction is
//                                        on (Ultra, or `--refraction`).
//
//   Row 2 — IoR + Beer-Lambert volume    transmission = 1, IoR fixed at
//                                        1.50, attenuationColor varies
//                                        across cool-blue / bottle-green
//                                        / amber-whiskey / smoke-gray.
//                                        Active only with refraction on.
//
//   Row 3 — real-world named showcase    mix of cube / bottle / cylinder
//                                        / sphere — ice cube, water
//                                        bottle, crystal prism, frosted
//                                        emissive lantern. Each cell uses
//                                        a different feature combination
//                                        from rows 0-2. Active only with
//                                        refraction on.
//
// ─── STRUCTURED OPAQUE BACKDROP ───────────────────────────────────────────
// Refraction reads the captured opaque scene (`opaqueSceneMap`, set 0 binding
// 4). Without structured opaque content behind the translucent grid, the
// distortion has nothing to bend visually — the demo would look like a
// plain alpha-blend layer over the sky. So we plant a striped back wall
// and a ground plane behind the grid, plus a few opaque colored reference
// spheres scattered behind. Those go to the OPAQUE bucket via plain
// `draw()` and the engine's vkCmdCopyImage step captures them into
// `opaqueSceneMap` before the translucent pass runs. The translucent grid
// then bends and tints that captured backdrop per material.
//
// ─── TIER STORY ───────────────────────────────────────────────────────────
//   --quality=high     row 0 visible (alpha-blend); rows 1-3 visible
//                      *but* the refraction branch is inactive — they
//                      degrade to alpha-blend with whatever surface
//                      shading mesh.frag computes. Useful for A/B-ing
//                      what refraction actually adds.
//   --quality=ultra    all 16 cells light up. Cubes in row 1 distort the
//                      striped backdrop with progressively stronger IoR;
//                      row 2 spheres absorb light along their thicknesses
//                      per Beer-Lambert; row 3 named objects tell their
//                      own stories.
//
// CLI is the canonical mGFX RenderQuality grammar:
//
//   ./mgfx_demo_translucent_grid                       # defaults to Ultra
//   ./mgfx_demo_translucent_grid --quality=high
//   ./mgfx_demo_translucent_grid --quality=ultra --no-refraction
//   ./mgfx_demo_translucent_grid --quality=high --refraction
//

#include <array>
#include <cstdio>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"

using namespace mgfx;

namespace {

constexpr float kCellSpacing  = 1.30f;
constexpr float kGridZ        = -0.5f;
constexpr float kBackdropZ    = -3.4f;     // far enough behind the grid
constexpr float kGroundY      = -2.30f;    // below the lowest row

math::vec3 cellPosition(int row, int col) {
    const float xStart = -1.5f * kCellSpacing;            // col 0  →  -1.95
    const float yStart = +1.5f * kCellSpacing + 0.10f;    // row 0  →  +2.05
    return math::vec3(xStart + static_cast<float>(col) * kCellSpacing,
                       yStart - static_cast<float>(row) * kCellSpacing,
                       kGridZ);
}

math::mat4 cellTransform(int row, int col, float meshScale = 1.0f) {
    auto m = glm::translate(math::mat4(1.0f), cellPosition(row, col));
    if (meshScale != 1.0f) {
        m = glm::scale(m, math::vec3(meshScale));
    }
    return m;
}

// Author one transmissive material from a small bag of the parameters we
// actually vary across the grid. Defaults match the "pure IoR refraction"
// preset (transmission=1, neutral attenuation, modest thickness). The grid
// then overrides only the fields that distinguish each cell.
pbr::Material makeTransmissive(const math::vec4& baseColor,
                               float roughness,
                               float ior,
                               float transmission,
                               float thickness               = 0.5f,
                               const math::vec3& attenuation = math::vec3(1.0f)) {
    pbr::Material m{};
    m.baseColorFactor    = baseColor;
    m.metallic           = 0.0f;
    m.roughness          = roughness;
    m.ior                = ior;
    m.transmissionFactor = transmission;
    m.thicknessFactor    = thickness;
    m.attenuationColor   = attenuation;
    return m;
}

}  // namespace

int main(int argc, const char** argv) try {
    // ─── 1. Resolve render quality ─────────────────────────────────────────
    // Default to Ultra. The demo's whole point is the transmission /
    // refraction pipeline, which gates on `quality.refractionEnabled`. At
    // Ultra that flag is on and rows 1-3 light up; at lower tiers the demo
    // still runs (rows 1-3 degrade to alpha-blend) so the "what does the
    // gate gate?" lesson stays observable.
    RenderQuality quality = RenderQuality::ultra();
    const auto qualityParse = quality.parseFromArgvDetailed(argc, argv);
    if (!qualityParse.success) {
        std::fprintf(stderr, "Render quality: %s\n", qualityParse.diagnostic.message.c_str());
        return 2;
    }

    Engine::Config cfg{};
    cfg.quality                  = quality;
    cfg;
    cfg.validateShaderContract   = true;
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

    // ─── 2. Procedural meshes ─────────────────────────────────────────────
    vk::Mesh sphere   = vk::Mesh::makeSphere(engine.context(),
                                              /*radius*/0.40f,
                                              /*meridians*/64, /*parallels*/32);
    vk::Mesh cube     = vk::Mesh::makeCube(engine.context());
    vk::Mesh cylinder = vk::Mesh::makeCylinder(engine.context(),
                                                /*radius*/0.30f,
                                                /*height*/0.85f,
                                                /*radialSegments*/48);
    vk::Mesh bottle   = vk::Mesh::makeBottle(engine.context(),
                                              /*bodyR*/0.32f,
                                              /*neckR*/0.11f,
                                              /*height*/1.00f,
                                              /*radialSegments*/48);
    vk::Mesh ground   = vk::Mesh::makePlane(engine.context(),
                                             /*size*/12.0f, /*subdiv*/1);
    vk::Mesh wallQuad = vk::Mesh::makePlane(engine.context(),
                                             /*size*/8.0f,  /*subdiv*/1);

    // ─── 3. Atmosphere + lights ───────────────────────────────────────────
    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.22f, 0.26f, 0.34f);
    atmo.zenithTint    = math::vec3(0.07f, 0.09f, 0.16f);
    atmo.worldRadiance = 0.55f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind                = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(-0.45f, -0.85f, -0.35f);
    reg.slots[0].color               = math::vec3(1.0f, 0.97f, 0.90f);
    reg.slots[0].radiance            = 2.8f;
    reg.slots[0].castsShadow         = true;
    reg.slots[1].kind                = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = math::vec3(0.55f, -0.20f, 0.55f);
    reg.slots[1].color               = math::vec3(0.55f, 0.72f, 1.00f);
    reg.slots[1].radiance            = 0.9f;
    engine.setLights(reg);

    // ─── 4. Opaque backdrop materials ─────────────────────────────────────
    // Stripes alternate light/dark so refraction distortion in row 1 reads
    // visibly: a refractive cube over a uniform-color background would
    // look identical to a plain alpha-blend cube. Each stripe is its own
    // small back-wall quad, offset along x.
    pbr::Material stripeLight{};
    stripeLight.baseColorFactor = math::vec4(0.78f, 0.80f, 0.82f, 1.0f);
    stripeLight.metallic = 0.0f; stripeLight.roughness = 0.85f;
    pbr::Material stripeDark{};
    stripeDark.baseColorFactor  = math::vec4(0.20f, 0.22f, 0.26f, 1.0f);
    stripeDark.metallic  = 0.0f; stripeDark.roughness  = 0.85f;
    pbr::Material stripeAccent{};
    stripeAccent.baseColorFactor= math::vec4(0.85f, 0.40f, 0.20f, 1.0f);
    stripeAccent.metallic= 0.0f; stripeAccent.roughness= 0.50f;

    pbr::Material groundMat{};
    groundMat.baseColorFactor   = math::vec4(0.32f, 0.33f, 0.36f, 1.0f);
    groundMat.metallic = 0.0f; groundMat.roughness = 0.80f;

    // Three reference spheres scattered behind the grid — distinct colors
    // so individual refraction taps can be matched back to a source.
    pbr::Material refRed{};
    refRed.baseColorFactor   = math::vec4(0.85f, 0.18f, 0.16f, 1.0f);
    refRed.metallic = 0.0f; refRed.roughness = 0.40f;
    pbr::Material refGreen{};
    refGreen.baseColorFactor = math::vec4(0.20f, 0.70f, 0.30f, 1.0f);
    refGreen.metallic = 0.0f; refGreen.roughness = 0.40f;
    pbr::Material refYellow{};
    refYellow.baseColorFactor= math::vec4(0.95f, 0.80f, 0.20f, 1.0f);
    refYellow.metallic = 0.0f; refYellow.roughness = 0.40f;

    using H = MaterialHandle;
    const H hStripeLight  = engine.materials()->createMaterial(stripeLight);
    const H hStripeDark   = engine.materials()->createMaterial(stripeDark);
    const H hStripeAccent = engine.materials()->createMaterial(stripeAccent);
    const H hGround       = engine.materials()->createMaterial(groundMat);
    const H hRefRed       = engine.materials()->createMaterial(refRed);
    const H hRefGreen     = engine.materials()->createMaterial(refGreen);
    const H hRefYellow    = engine.materials()->createMaterial(refYellow);

    // ─── 5. Translucent grid materials ────────────────────────────────────
    // ── Row 0 — alpha-blend only (transmission = 0, ior = 1)
    // The legacy translucent path: SRC_ALPHA / ONE_MINUS_SRC_ALPHA over
    // the captured opaque scene. The refraction branch is inactive both
    // because ior is 1.0 and because transmission is 0.0.
    pbr::Material r0c0 = makeTransmissive(
        /*color*/ math::vec4(0.96f, 0.98f, 1.00f, 0.30f),
        /*rough*/ 0.05f, /*ior*/ 1.0f, /*transm*/ 0.0f);
    pbr::Material r0c1 = makeTransmissive(
        math::vec4(0.55f, 0.75f, 1.00f, 0.40f),
        0.05f, 1.0f, 0.0f);
    pbr::Material r0c2 = makeTransmissive(
        math::vec4(0.45f, 0.95f, 0.55f, 0.40f),
        0.05f, 1.0f, 0.0f);
    pbr::Material r0c3 = makeTransmissive(
        math::vec4(0.95f, 0.65f, 0.30f, 0.55f),
        0.55f, 1.0f, 0.0f);   // frosted amber

    // ── Row 1 — pure IoR refraction (cubes; varying ior)
    // baseColorFactor.alpha set to 1.0 — the refraction branch overwrites
    // the alpha-blend output and forces destination-replace. Transmission
    // is 1.0 so all incoming light is sent through the medium.
    pbr::Material r1c0 = makeTransmissive(
        math::vec4(0.97f, 0.99f, 1.00f, 1.0f),
        0.05f, /*ior*/ 1.31f, 1.0f);  // water / ice
    pbr::Material r1c1 = makeTransmissive(
        math::vec4(0.97f, 0.99f, 1.00f, 1.0f),
        0.05f, /*ior*/ 1.45f, 1.0f);  // acrylic
    pbr::Material r1c2 = makeTransmissive(
        math::vec4(0.97f, 0.99f, 1.00f, 1.0f),
        0.05f, /*ior*/ 1.50f, 1.0f);  // window glass
    pbr::Material r1c3 = makeTransmissive(
        math::vec4(0.97f, 0.99f, 1.00f, 1.0f),
        0.05f, /*ior*/ 1.55f, 1.0f);  // heavy crown

    // ── Row 2 — IoR + Beer-Lambert volume tint (spheres; ior = 1.50)
    // Same shape and roughness; only `attenuationColor` varies. The
    // shader multiplies the captured scene by attenuationColor before
    // mixing into finalColor — a single-tap simplification of Beer-Lambert
    // absorption. Thickness is bumped above the default to give the tint
    // visible reach.
    pbr::Material r2c0 = makeTransmissive(
        math::vec4(0.96f, 0.98f, 1.00f, 1.0f),
        0.05f, 1.50f, 1.0f, /*thick*/ 1.5f,
        /*atten*/ math::vec3(0.55f, 0.78f, 1.00f));   // cool blue
    pbr::Material r2c1 = makeTransmissive(
        math::vec4(0.96f, 0.98f, 1.00f, 1.0f),
        0.05f, 1.50f, 1.0f, 1.5f,
        math::vec3(0.45f, 1.00f, 0.55f));             // bottle green
    pbr::Material r2c2 = makeTransmissive(
        math::vec4(0.96f, 0.98f, 1.00f, 1.0f),
        0.05f, 1.50f, 1.0f, 1.5f,
        math::vec3(1.00f, 0.65f, 0.20f));             // amber whiskey
    pbr::Material r2c3 = makeTransmissive(
        math::vec4(0.96f, 0.98f, 1.00f, 1.0f),
        0.05f, 1.50f, 1.0f, 2.0f,
        math::vec3(0.30f, 0.30f, 0.32f));             // smoke gray

    // ── Row 3 — real-world named objects with mixed shapes / features
    // Ice cube — frosted surface (high roughness for the surface layer),
    // moderate transmission so the cube still reads as solid white from
    // the front, slight blue volume tint, thick (a real ice cube is ~3 cm).
    pbr::Material r3c0 = makeTransmissive(
        math::vec4(0.94f, 0.97f, 1.00f, 1.0f),
        /*rough*/ 0.18f, /*ior*/ 1.31f, /*transm*/ 0.85f, /*thick*/ 2.0f,
        /*atten*/ math::vec3(0.84f, 0.92f, 1.00f));

    // Water bottle — clear (low roughness), full transmission, neutral
    // tint with the faintest cool cast. Bottle mesh has thin walls so the
    // refraction reads as edge-only distortion through the body.
    pbr::Material r3c1 = makeTransmissive(
        math::vec4(0.96f, 0.99f, 1.00f, 1.0f),
        0.05f, /*ior*/ 1.33f, 1.0f, /*thick*/ 0.8f,
        math::vec3(0.92f, 0.97f, 1.00f));

    // Crystal prism — high IoR, full transmission, faint pink-purple tint
    // plus a self-emissive sparkle so it reads as a luminous gem when bloom
    // is on. The cylinder mesh's flat caps make the IoR refraction read as
    // long axial distortion lines through the body.
    pbr::Material r3c2 = makeTransmissive(
        math::vec4(0.95f, 0.95f, 1.00f, 1.0f),
        0.05f, /*ior*/ 1.55f, 1.0f, /*thick*/ 1.8f,
        math::vec3(0.95f, 0.78f, 1.00f));
    r3c2.emissiveFactor   = math::vec3(0.55f, 0.30f, 0.85f);
    r3c2.emissiveStrength = 0.7f;

    // Frosted lantern — sphere with high surface roughness (frosted
    // exterior) + warm interior emission. Transmission is partial (0.7)
    // so the surface itself remains visible as a soft shell.
    pbr::Material r3c3 = makeTransmissive(
        math::vec4(0.98f, 0.92f, 0.85f, 1.0f),
        /*rough*/ 0.65f, /*ior*/ 1.50f, /*transm*/ 0.70f, /*thick*/ 1.4f,
        math::vec3(0.98f, 0.85f, 0.65f));
    r3c3.emissiveFactor   = math::vec3(2.4f, 1.4f, 0.55f);
    r3c3.emissiveStrength = 1.0f;

    const std::array<H, 16> cells = {
        engine.materials()->createMaterial(r0c0), engine.materials()->createMaterial(r0c1),
        engine.materials()->createMaterial(r0c2), engine.materials()->createMaterial(r0c3),
        engine.materials()->createMaterial(r1c0), engine.materials()->createMaterial(r1c1),
        engine.materials()->createMaterial(r1c2), engine.materials()->createMaterial(r1c3),
        engine.materials()->createMaterial(r2c0), engine.materials()->createMaterial(r2c1),
        engine.materials()->createMaterial(r2c2), engine.materials()->createMaterial(r2c3),
        engine.materials()->createMaterial(r3c0), engine.materials()->createMaterial(r3c1),
        engine.materials()->createMaterial(r3c2), engine.materials()->createMaterial(r3c3),
    };

    // ─── 6. Camera + legend ──────────────────────────────────────────────
    Camera cam{
        .eye      = math::vec3(0.0f, 0.30f, 6.4f),
        .target   = math::vec3(0.0f, 0.10f, 0.0f),
        .fovYRad  = math::radians(46.0f),
    };

    const std::string legend =
        std::string("RenderQuality: ") + qualityTierName(quality.tier) + "\n"
        "Row 0 (alpha-blend):     clear / blue / green / amber-frost\n"
        "Row 1 (pure IoR):        cubes  ior 1.31 / 1.45 / 1.50 / 1.55\n"
        "Row 2 (volume tint):     blue / green / amber / smoke (ior 1.50)\n"
        "Row 3 (showcase):        ice / water bottle / crystal / lantern";

    // ─── 7. Render loop ──────────────────────────────────────────────────
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        engine.runFrame(cam, [&](Drawable& draw) {
            // ── Opaque backdrop (recorded before translucent so the
            // engine's vkCmdCopyImage captures it into opaqueSceneMap).
            //
            // Ground plane — `makePlane` emits a unit-normal-up plane
            // centred at origin; translate down to kGroundY.
            draw.draw(ground, hGround,
                       glm::translate(math::mat4(1.0f),
                                       math::vec3(0.0f, kGroundY, 0.0f)));

            // Striped back wall — five vertical slabs alternating
            // light/dark with one accent slab in the middle. Each slab is
            // a wallQuad rotated 90° about X (so its surface faces +Z).
            // Slabs stack along x; we manually scale x so they look like
            // 0.8m-wide stripes. wallQuad is 8m on a side, so the +y
            // extent reads as 8m tall when the rotation makes y → world-y.
            auto stripeAt = [](float x) {
                math::mat4 m(1.0f);
                m = glm::translate(m, math::vec3(x, 0.0f, kBackdropZ));
                m = glm::rotate(m, math::radians(90.0f),
                                 math::vec3(1.0f, 0.0f, 0.0f));
                m = glm::scale(m, math::vec3(0.10f, 1.0f, 1.0f));
                return m;
            };
            draw.draw(wallQuad, hStripeLight,  stripeAt(-3.2f));
            draw.draw(wallQuad, hStripeDark,   stripeAt(-1.6f));
            draw.draw(wallQuad, hStripeAccent, stripeAt( 0.0f));
            draw.draw(wallQuad, hStripeDark,   stripeAt( 1.6f));
            draw.draw(wallQuad, hStripeLight,  stripeAt( 3.2f));

            // Three opaque reference spheres scattered between the back
            // wall and the grid — close enough to show through the
            // translucent objects, far enough back to not collide.
            auto sphereAt = [&](float x, float y, float z, H h) {
                draw.draw(sphere, h, glm::translate(math::mat4(1.0f),
                                                     math::vec3(x, y, z)));
            };
            sphereAt(-2.4f,  0.6f, -2.2f, hRefRed);
            sphereAt( 0.0f, -0.8f, -2.4f, hRefGreen);
            sphereAt( 2.6f,  1.2f, -2.0f, hRefYellow);

            // ── Row 0 — alpha-blend translucent (spheres)
            for (int c = 0; c < 4; ++c) {
                draw.drawTranslucent(sphere, cells[0 * 4 + c],
                                      cellTransform(0, c));
            }
            // ── Row 1 — IoR refraction cubes (scaled to 0.8 side length)
            for (int c = 0; c < 4; ++c) {
                draw.drawTranslucent(cube, cells[1 * 4 + c],
                                      cellTransform(1, c, 0.40f));
            }
            // ── Row 2 — volume-tinted spheres
            for (int c = 0; c < 4; ++c) {
                draw.drawTranslucent(sphere, cells[2 * 4 + c],
                                      cellTransform(2, c));
            }
            // ── Row 3 — real-world named objects (mixed shapes)
            //   col 0: ice cube
            draw.drawTranslucent(cube,     cells[3 * 4 + 0],
                                  cellTransform(3, 0, 0.42f));
            //   col 1: water bottle
            draw.drawTranslucent(bottle,   cells[3 * 4 + 1],
                                  cellTransform(3, 1, 0.55f));
            //   col 2: crystal prism (cylinder, slight tilt for visual interest)
            {
                math::mat4 m = cellTransform(3, 2);
                m = glm::rotate(m, math::radians(20.0f),
                                 math::vec3(0.0f, 0.0f, 1.0f));
                draw.drawTranslucent(cylinder, cells[3 * 4 + 2], m);
            }
            //   col 3: frosted emissive lantern
            draw.drawTranslucent(sphere,   cells[3 * 4 + 3],
                                  cellTransform(3, 3));

            // Top-left legend.
            draw.drawText(legend, math::vec2(16.0f, 14.0f), 18.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx translucent_grid demo] fatal: %s\n", e.what());
    return 1;
}
