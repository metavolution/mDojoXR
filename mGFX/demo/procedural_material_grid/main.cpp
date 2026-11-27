// demo/procedural_material_grid/main.cpp
//
// Procedural Test Grid: a compact engine-render pipeline exercise with no
// GLB/USD/asset loading. The demo creates every mesh and material in process,
// then submits them through the normal Engine facade:
//
//   RenderQuality -> Engine::Config -> Engine
//   pbr::procedural_grid::materialTestGrid()
//   -> Engine::createMaterial()
//   -> Drawable::draw / drawTranslucent()
//
// The grid intentionally escalates from simple opaque surfaces to transparent,
// transmissive, and emissive cases so the same scene can validate Basic,
// Standard, High, and Ultra feature gates.

#include <array>
#include <cmath>
#include <cstddef>
#include <exception>
#include <cstdio>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"
#include "mgfx/pbr/ProceduralMaterialGrid.h"

using namespace mgfx;

namespace {

constexpr float kCellSpacing = 1.30f;
constexpr float kGridZ = -0.35f;
constexpr float kBackdropZ = -3.35f;
constexpr float kGroundY = -2.35f;

math::vec3 cellPosition(int row, int col) {
    const float xStart = -1.5f * kCellSpacing;
    const float yStart = +1.5f * kCellSpacing + 0.10f;
    return math::vec3(xStart + static_cast<float>(col) * kCellSpacing,
                      yStart - static_cast<float>(row) * kCellSpacing,
                      kGridZ);
}

math::mat4 cellTransform(int row, int col, float scale = 1.0f) {
    math::mat4 m(1.0f);
    m = glm::translate(m, cellPosition(row, col));
    if (scale != 1.0f) {
        m = glm::scale(m, math::vec3(scale));
    }
    return m;
}

math::vec3 labelAnchor(int row, int col) {
    math::vec3 p = cellPosition(row, col);
    p.y -= 0.58f;
    return p;
}

pbr::Material makeBackdropMaterial(const math::vec4& color,
                                   float roughness = 0.75f) {
    pbr::Material m{};
    m.baseColorFactor = color;
    m.roughness = roughness;
    return m;
}

}  // namespace

int main(int argc, const char** argv) try {
    RenderQuality quality = RenderQuality::ultra();
    const auto qualityParse = quality.parseFromArgvDetailed(argc, argv);
    if (!qualityParse.success) {
        std::fprintf(stderr, "Render quality: %s\n", qualityParse.diagnostic.message.c_str());
        return 2;
    }

    Engine::Config cfg{};
    cfg.quality = quality;
    cfg;
    cfg.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 20.0f;
#endif

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, cfg);

    vk::Mesh sphere = vk::Mesh::makeSphere(engine.context(),
                                           0.40f,
                                           64,
                                           32);
    vk::Mesh cube = vk::Mesh::makeCube(engine.context());
    vk::Mesh cylinder = vk::Mesh::makeCylinder(engine.context(),
                                               0.32f,
                                               0.85f,
                                               48);
    vk::Mesh bottle = vk::Mesh::makeBottle(engine.context(),
                                           0.32f,
                                           0.11f,
                                           1.00f,
                                           48);
    vk::Mesh ground = vk::Mesh::makePlane(engine.context(), 12.0f, 1);
    vk::Mesh wallQuad = vk::Mesh::makePlane(engine.context(), 8.0f, 1);

    auto meshFor = [&](pbr::procedural_grid::TestGridShape shape) -> const vk::Mesh& {
        using pbr::procedural_grid::TestGridShape;
        switch (shape) {
            case TestGridShape::Sphere:   return sphere;
            case TestGridShape::Cube:     return cube;
            case TestGridShape::Cylinder: return cylinder;
            case TestGridShape::Bottle:   return bottle;
        }
        return sphere;
    };

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.20f, 0.24f, 0.32f);
    atmo.zenithTint = math::vec3(0.06f, 0.08f, 0.15f);
    atmo.worldRadiance = 0.55f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = math::vec3(-0.45f, -0.85f, -0.35f);
    lights.slots[0].color = math::vec3(1.0f, 0.97f, 0.90f);
    lights.slots[0].radiance = 2.8f;
    lights.slots[0].castsShadow = true;
    lights.slots[1].kind = pbr::LightKind::Directional;
    lights.slots[1].positionOrDirection = math::vec3(0.55f, -0.20f, 0.55f);
    lights.slots[1].color = math::vec3(0.55f, 0.72f, 1.00f);
    lights.slots[1].radiance = 0.9f;
    engine.setLights(lights);

    const auto cells = pbr::procedural_grid::materialTestGrid();

    std::array<MaterialHandle, 16> cellMaterials{};
    for (std::size_t i = 0; i < cells.size(); ++i) {
        cellMaterials[i] = engine.materials()->createMaterial(cells[i].material);
    }

    const MaterialHandle hGround = engine.materials()->createMaterial(
        makeBackdropMaterial(math::vec4(0.30f, 0.31f, 0.34f, 1.0f), 0.82f));
    const MaterialHandle hStripeLight = engine.materials()->createMaterial(
        makeBackdropMaterial(math::vec4(0.78f, 0.80f, 0.82f, 1.0f), 0.86f));
    const MaterialHandle hStripeDark = engine.materials()->createMaterial(
        makeBackdropMaterial(math::vec4(0.18f, 0.20f, 0.24f, 1.0f), 0.86f));
    const MaterialHandle hStripeAccent = engine.materials()->createMaterial(
        makeBackdropMaterial(math::vec4(0.88f, 0.48f, 0.18f, 1.0f), 0.54f));
    const MaterialHandle hRefBlue = engine.materials()->createMaterial(
        makeBackdropMaterial(math::vec4(0.18f, 0.38f, 0.95f, 1.0f), 0.42f));
    const MaterialHandle hRefGreen = engine.materials()->createMaterial(
        makeBackdropMaterial(math::vec4(0.20f, 0.72f, 0.32f, 1.0f), 0.42f));
    const MaterialHandle hRefRed = engine.materials()->createMaterial(
        makeBackdropMaterial(math::vec4(0.88f, 0.20f, 0.14f, 1.0f), 0.42f));

    Camera cam{
        .eye = math::vec3(0.0f, 0.30f, 6.4f),
        .target = math::vec3(0.0f, 0.08f, 0.0f),
        .fovYRad = math::radians(46.0f),
    };

    const std::string header =
        std::string("RenderQuality: ") + qualityTierName(quality.tier)
        + "   |   Procedural Test Grid"
        + "   |   built-in meshes + internal PBR materials";

    auto labelText = [&](std::size_t i) -> std::string {
        const auto& cell = cells[i];
        std::string txt(cell.name);
        txt += " / ";
        txt += pbr::procedural_grid::shapeName(cell.shape);
        return txt;
    };

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;
        const float orbitRadius = 6.4f;
        const float orbitTheta = static_cast<float>(t) * 0.14f;
        cam.eye = math::vec3(std::sin(orbitTheta) * orbitRadius,
                             0.35f,
                             std::cos(orbitTheta) * orbitRadius);

        engine.runFrame(cam, [&](Drawable& draw) {
            draw.draw(ground, hGround,
                      glm::translate(math::mat4(1.0f),
                                     math::vec3(0.0f, kGroundY, 0.0f)));

            auto stripeAt = [](float x) {
                math::mat4 m(1.0f);
                m = glm::translate(m, math::vec3(x, 0.0f, kBackdropZ));
                m = glm::rotate(m, math::radians(90.0f),
                                math::vec3(1.0f, 0.0f, 0.0f));
                m = glm::scale(m, math::vec3(0.10f, 1.0f, 1.0f));
                return m;
            };
            draw.draw(wallQuad, hStripeLight, stripeAt(-3.2f));
            draw.draw(wallQuad, hStripeDark, stripeAt(-1.6f));
            draw.draw(wallQuad, hStripeAccent, stripeAt(0.0f));
            draw.draw(wallQuad, hStripeDark, stripeAt(1.6f));
            draw.draw(wallQuad, hStripeLight, stripeAt(3.2f));

            draw.draw(sphere, hRefBlue,
                      glm::translate(math::mat4(1.0f),
                                     math::vec3(-2.4f, 0.7f, -2.2f)));
            draw.draw(sphere, hRefGreen,
                      glm::translate(math::mat4(1.0f),
                                     math::vec3(0.0f, -0.8f, -2.4f)));
            draw.draw(sphere, hRefRed,
                      glm::translate(math::mat4(1.0f),
                                     math::vec3(2.6f, 1.2f, -2.0f)));

            for (std::size_t i = 0; i < cells.size(); ++i) {
                const int row = static_cast<int>(i / 4u);
                const int col = static_cast<int>(i % 4u);
                const auto& cell = cells[i];
                const auto model = cellTransform(row, col, cell.scale);
                if (cell.translucent) {
                    draw.drawTranslucent(meshFor(cell.shape),
                                         cellMaterials[i],
                                         model);
                } else {
                    draw.draw(meshFor(cell.shape), cellMaterials[i], model);
                }
            }

            constexpr float kLabelPx = 14.0f;
            constexpr float kGlyphAdvancePx = kLabelPx * 0.55f;
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const int row = static_cast<int>(i / 4u);
                const int col = static_cast<int>(i % 4u);
                const auto pix = engine.projectToScreen(labelAnchor(row, col));
                if (!pix) continue;
                const std::string txt = labelText(i);
                const float widthPx = static_cast<float>(txt.size()) * kGlyphAdvancePx;
                const math::vec2 anchor(pix->x - widthPx * 0.5f, pix->y);
                draw.drawText(txt, anchor, kLabelPx);
            }

            draw.drawText(header, math::vec2(16.0f, 14.0f), 16.0f);
        });
    }

    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx procedural_material_grid demo] fatal: %s\n", e.what());
    return 1;
}
