//
// mGFX/demo/procedural_dojo_room/main.cpp — Standalone showcase & headless
// qualification runner for the Procedural Spaceship Temple Meditation Zen Dojo
// & Algebraic Room Extension Semiring.
//

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <span>
#include <string>
#include <string_view>

#include "mgfx/Engine.h"
#include "mgfx/procedural/SpaceshipDojoRoom.h"
#include "mgfx/procedural/SpaceshipDojoRoomHost.h"
#include "mgfx/scene/AssetValidation.h"

using namespace mgfx;
using namespace mgfx::procedural;

namespace {

struct CliOptions {
    std::string         recipeName    = "sanctuary";
    DojoPerformanceTier tier          = DojoPerformanceTier::Medium;
    std::uint64_t       seed          = 0xD010'50AC'E5E2'2026ULL;
    float               density       = 1.0f;
    bool                headlessCheck = false;
    int                 maxFrames     = 0;
};

CliOptions parseCli(int argc, char** argv) {
    CliOptions opt{};
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--headless-check") {
            opt.headlessCheck = true;
        } else if (arg.starts_with("--recipe=")) {
            opt.recipeName = std::string(arg.substr(9));
        } else if (arg.starts_with("--tier=")) {
            std::string_view t = arg.substr(7);
            if (t == "low")       opt.tier = DojoPerformanceTier::Low;
            else if (t == "high") opt.tier = DojoPerformanceTier::High;
            else                  opt.tier = DojoPerformanceTier::Medium;
        } else if (arg.starts_with("--seed=")) {
            opt.seed = std::strtoull(std::string(arg.substr(7)).c_str(), nullptr, 0);
        } else if (arg.starts_with("--density=")) {
            opt.density = std::strtof(std::string(arg.substr(10)).c_str(), nullptr);
        } else if (arg.starts_with("--frames=")) {
            opt.maxFrames = std::atoi(std::string(arg.substr(9)).c_str());
        }
    }
    return opt;
}

DojoRoomRecipe buildSelectedRecipe(const CliOptions& opt) {
    if (opt.recipeName == "canonical") {
        auto r = makeCanonicalRoom01Recipe(opt.seed, opt.tier);
        r.baseRoom.featureDensity = opt.density;
        return r;
    }
    if (opt.recipeName == "crystal") {
        return makeCrystalOvergrowthRecipe(opt.seed, opt.tier, opt.density);
    }
    return makeZenSanctuaryDojoRecipe(opt.seed, opt.tier, opt.density);
}

void printRoomReport(const DojoRoomReport& r, const char* label) {
    std::printf(
        "[procedural_dojo_room] %s | seed=0x%016llx | texRes=%ux%u | maxPasses=%u\n"
        "  objects=%zu | instances=%zu | vertices=%zu | triangles=%zu | materials=%zu | textures=%zu (%.2f MB)\n"
        "  lights=%zu | baseAnchors=%zu | spawnedChildAnchors=%zu | keepoutRejected=%zu\n"
        "  bounds=[%.2f, %.2f, %.2f]..[%.2f, %.2f, %.2f] | digest=0x%016llx\n",
        label,
        static_cast<unsigned long long>(r.masterSeed),
        r.textureResolution, r.textureResolution,
        r.maxDecorationPasses,
        r.totalObjects, r.totalInstances, r.totalVertices, r.totalTriangles,
        r.totalMaterials, r.totalTextures,
        static_cast<double>(r.totalTextureBytes) / (1024.0 * 1024.0),
        r.totalLights, r.baseSubspaceAnchors, r.spawnedSubspaceAnchors, r.keepoutRejectedCount,
        r.worldBoundsMin.x, r.worldBoundsMin.y, r.worldBoundsMin.z,
        r.worldBoundsMax.x, r.worldBoundsMax.y, r.worldBoundsMax.z,
        static_cast<unsigned long long>(r.deterministicDigest));
}

} // namespace

int main(int argc, char** argv) try {
    const CliOptions opt = parseCli(argc, argv);

    if (opt.headlessCheck) {
        for (const char* name : {"canonical", "sanctuary", "crystal"}) {
            CliOptions subOpt = opt;
            subOpt.recipeName = name;
            DojoRoomRecipe recipe = buildSelectedRecipe(subOpt);
            recipe.baseRoom.registerTexturesInEmbeddedStore = false;

            const ProceduralRoomState state = generateSpaceshipDojoRoom(recipe);
            printRoomReport(state.report, name);

            const auto val = scene::validateScene(state.scene);
            if (!val.ok) {
                for (const auto& err : val.errors) {
                    std::fprintf(stderr, "  [validateScene FAIL] %s\n", err.c_str());
                }
                return 1;
            }
        }
        // Also qualify the 4-room linear and 6-room cruciform Spaceship Temple Complexes
        for (bool cruciform : {false, true}) {
            DojoTempleComplexRecipe complexRecipe = cruciform
                ? makeCruciformTempleComplexRecipe(opt.seed, opt.tier, opt.density)
                : makeCanonicalTempleComplexRecipe(opt.seed, opt.tier, opt.density);
            for (auto& node : complexRecipe.nodes) {
                node.recipe.baseRoom.registerTexturesInEmbeddedStore = false;
            }
            const ProceduralTempleComplexState complex = generateSpaceshipTempleComplex(complexRecipe);
            printRoomReport(complex.mergedState.report,
                            cruciform ? "cruciform(6-room)" : "complex(4-room)");
            const auto val = scene::validateScene(complex.mergedState.scene);
            if (!val.ok) {
                for (const auto& err : val.errors) {
                    std::fprintf(stderr, "  [validateScene FAIL (complex)] %s\n", err.c_str());
                }
                return 1;
            }
        }
        std::printf("[procedural_dojo_room] Headless qualification PASSED for all 5 recipes (including 4-room & 6-room complexes).\n");
        return 0;
    }

    const bool isComplexMode = (opt.recipeName == "complex" || opt.recipeName == "cruciform");

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 1920,
        .height = 1080,
        .title  = "mGFX — Procedural Spaceship Zen Dojo & Algebraic Extension Ring",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    RenderQuality quality = (opt.tier == DojoPerformanceTier::Low)    ? RenderQuality::mobile()
                          : (opt.tier == DojoPerformanceTier::High)   ? RenderQuality::high()
                                                                      : RenderQuality::standard();

    Engine::Config engCfg{};
    engCfg.quality            = quality;
    engCfg.clusteredStudioPbr = true;
    engCfg.postProcess.tonemapCurve = pbr::TonemapCurve::AgXPunchy;
    engCfg.postProcess.exposure     = 1.15f;

    Engine engine(ctx, swap, loop, engCfg);
    SpaceshipDojoRoomHost sanctuaryHost;
    if (isComplexMode) {
        sanctuaryHost.rebuildComplex(
            engine,
            (opt.recipeName == "cruciform")
                ? makeCruciformTempleComplexRecipe(opt.seed, opt.tier, opt.density)
                : makeCanonicalTempleComplexRecipe(opt.seed, opt.tier, opt.density),
            DojoSanctuarySemanticConfig{
                .preset = (opt.recipeName == "cruciform")
                    ? DojoSanctuaryPreset::CruciformTempleComplex
                    : DojoSanctuaryPreset::MultiRoomTempleComplex,
                .seed           = opt.seed,
                .tier           = opt.tier,
                .featureDensity = opt.density,
            });
    } else {
        sanctuaryHost.rebuild(engine, buildSelectedRecipe(opt));
    }
    printRoomReport(sanctuaryHost.report(), opt.recipeName.c_str());

    const auto& handle = sanctuaryHost.sceneHandle();
    if (handle.atmosphereAuthored) {
        engine.setAtmosphere(handle.atmosphere);
    }
    pbr::LightSourceRegistry lightReg{};
    lightReg.merge(handle.lights);
    engine.setLights(lightReg);

    Camera cam{};
    cam.fovYRad = math::radians(58.0f);

    const std::vector<math::vec3> complexSpline = isComplexMode
        ? sampleTempleComplexCatmullRomTrack(sanctuaryHost.complexState(), 24)
        : std::vector<math::vec3>{};

    int frameIdx = 0;
    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;

        if (isComplexMode && complexSpline.size() >= 2U) {
            const float u = 0.5f - 0.5f * std::cos(static_cast<float>(t) * 0.08f);
            const float scaled = u * static_cast<float>(complexSpline.size() - 1U);
            const std::size_t idx = std::min(static_cast<std::size_t>(scaled), complexSpline.size() - 2U);
            const float frac = scaled - static_cast<float>(idx);
            cam.eye    = glm::mix(complexSpline[idx], complexSpline[idx + 1U], frac);
            cam.target = complexSpline[std::min(idx + 3U, complexSpline.size() - 1U)];
            engine.setAtmosphere(
                evaluateTempleComplexAtmosphere(sanctuaryHost.complexState(), cam.eye));
        } else {
            // Smooth meditation glide along the central keepout corridor Z in [0, 48]
            const float zGlide = 24.0f + 20.0f * std::sin(static_cast<float>(t) * 0.18f);
            const float lookX  = 3.5f * std::sin(static_cast<float>(t) * 0.35f);
            cam.eye    = math::vec3(0.0f, 0.45f, zGlide);
            cam.target = math::vec3(lookX, 0.25f, zGlide + 12.0f);
        }

        sanctuaryHost.updateDynamicModulation(static_cast<float>(t), 0.65f);
        const auto ext = swap.extent();
        const float aspect = (ext.height > 0U)
            ? (static_cast<float>(ext.width) / static_cast<float>(ext.height))
            : (16.0f / 9.0f);

        engine.runFrame(cam, [&](Drawable& d) {
            sanctuaryHost.drawPortalCulled(d, cam, aspect);
        });

        ++frameIdx;
        if (opt.maxFrames > 0 && frameIdx >= opt.maxFrames) {
            break;
        }
    }

    engine.waitIdle();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "[procedural_dojo_room] fatal: %s\n", e.what());
    return 1;
}
