// demo/asset_load/main.cpp — load a GLB and a USDZ side-by-side.
//
// ─── WHAT THIS DEMO PROVES ─────────────────────────────────────────────────
// The user-facing payoff for the entire Phase 4 asset-loader build-out:
//   ① one process, two formats (glTF binary + Universal Scene Description
//      compressed package), same render pipeline, no plumbing differences;
//   ② GLB internal images and USDZ archive members both reach the GPU
//      through `EmbeddedImageStore` — zero `/tmp` files, zero fopen of
//      archive members, zero base64 round-trips;
//   ③ both formats round-trip through `Scene → Engine::adopt(...) →
//      SceneHandle` and render side-by-side via the canonical replay shape
//      documented in `mgfx/scene/SceneHandle.h`.
//
// The demo keeps layout policy local; CPU geometry queries live in scene/.
//
// CLI:
//   --glb=<path>     (default: assets/gfx-assets/rooms/room01-complete.glb)
//   --usdz=<path>    (default: assets/gfx-assets/SC2Artanis.usdz)
//   --no-usd         skip the USDZ slot if pxr isn't present at build time
//
// Layout: GLB on the left (x=-2.0), USDZ on the right (x=+2.0). Each scene
// is fitted into a box of half-extent one using undeformed source vertices,
// including per-instance transforms. The camera frames only loaded assets.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mgfx/Engine.h"
#include "mgfx/CameraFraming.h"
#include "mgfx/pbr/LightPlacement.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/SceneGeometryBounds.h"
#include "mgfx/scene/UniversalAssetLoader.h"
#include "mgfx/scene/gltf/GLTFLoader.h"
#if MGFX_HAS_USD
#  include "mgfx/scene/usd/USDLoader.h"
#endif

using namespace mgfx;

namespace {

struct CliArgs {
    std::string glbPath  = "assets/gfx-assets/rooms/room01-complete.glb";
    std::string usdzPath = "assets/gfx-assets/SC2Artanis.usdz";
    bool        useUsd   = true;
};

CliArgs parseCli(int argc, char** argv) {
    CliArgs a;
    for (int i = 1; i < argc; ++i) {
        std::string_view s = argv[i];
        constexpr std::string_view kGlb  = "--glb=";
        constexpr std::string_view kUsdz = "--usdz=";
        if (s.starts_with(kGlb))       a.glbPath  = std::string(s.substr(kGlb.size()));
        else if (s.starts_with(kUsdz)) a.usdzPath = std::string(s.substr(kUsdz.size()));
        else if (s == "--no-usd")      a.useUsd   = false;
        else std::fprintf(stderr, "[asset_load] ignoring unknown arg: %s\n", argv[i]);
    }
    return a;
}

// Sample layout policy, evaluated once before adoption. Double intermediates
// avoid overflow when two finite AABB endpoints have a large separation.
std::optional<math::mat4> fitMatrix(const scene::SceneGeometryBounds& bounds,
                                  const math::vec3& targetCentre,
                                  float targetHalfExtent) {
    if (!std::isfinite(targetHalfExtent) || targetHalfExtent <= 0.0f) return std::nullopt;
    double maxHalf = 1e-6;
    double centre[3]{};
    for (int axis = 0; axis < 3; ++axis) {
        const double low = bounds.minimum[axis], high = bounds.maximum[axis];
        if (!std::isfinite(low) || !std::isfinite(high) || low > high ||
            !std::isfinite(targetCentre[axis])) return std::nullopt;
        centre[axis] = low + (high - low) * 0.5;
        maxHalf = std::max(maxHalf, (high - low) * 0.5);
    }
    const float scale = static_cast<float>(targetHalfExtent / maxHalf);
    if (!std::isfinite(scale) || scale <= 0.0f) return std::nullopt;
    math::mat4 result(1.0f);
    for (int axis = 0; axis < 3; ++axis) {
        const double translation = targetCentre[axis] - double(scale) * centre[axis];
        if (!std::isfinite(translation) ||
            std::abs(translation) > std::numeric_limits<float>::max()) return std::nullopt;
        result[axis][axis] = scale;
        result[3][axis] = static_cast<float>(translation);
    }
    return result;
}

void drawHandle(Drawable& d, const scene::SceneHandle& h, const math::mat4& fit) {
    scene::drawSceneHandle(d, h, fit);
}

}  // anonymous namespace

int main(int argc, char** argv) try {
    const CliArgs cli = parseCli(argc, argv);

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — asset_load (GLB ⟷ USDZ)",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, Engine::Config{
        .validateShaderContract  = true,
#ifdef MGFX_DEMO_SHADER_DIR
        .shaderSourceDir         = MGFX_DEMO_SHADER_DIR,
#endif
    });

    // ── Loader registration ──────────────────────────────────────────────
    scene::UniversalAssetLoader loader;
    loader.registerFormatLoader(std::make_unique<scene::gltf::GLTFLoader>());
#if MGFX_HAS_USD
    if (cli.useUsd) {
        loader.registerFormatLoader(std::make_unique<scene::usd::USDLoader>());
    }
#endif

    struct LoadedAsset {
        scene::SceneHandle handle;
        math::mat4         fit = math::mat4(1.0f);
        std::optional<math::BoundingSphere> framingBounds;
    };

    auto loadAndAdopt = [&](const std::string& path,
                              const math::vec3& centre,
                              float halfExtent) -> LoadedAsset {
        LoadedAsset la;
        auto outcome = loader.loadAsset(path);
        scene::EmbeddedSceneSourcesGuard embeddedSources(outcome.scene);
        if (!outcome.success) {
            std::fprintf(stderr, "[asset_load] load failed for '%s'\n", path.c_str());
            return la;
        }
        std::printf("[asset_load] %s : %zu objects / %zu meshes / %zu materials / %zu textures / %zu lights / %zu tris\n",
                    path.c_str(),
                    outcome.scene.objects.size(),
                    outcome.scene.meshes.size(),
                    outcome.scene.materials.size(),
                    outcome.scene.textures.size(),
                    outcome.scene.lights.size(),
                    outcome.scene.triangleCount());
        const auto bounds = scene::measureSceneGeometryBounds(outcome.scene);
        if (!bounds || !*bounds) {
            std::fprintf(stderr, "[asset_load] '%s': %s\n", path.c_str(),
                bounds ? "no source geometry to frame" : "source bounds rejected (invalid data or work limit)");
            return la;
        }
        const auto fit = fitMatrix(**bounds, centre, halfExtent);
        if (!fit) {
            std::fprintf(stderr, "[asset_load] '%s': unrepresentable layout transform\n", path.c_str());
            return la;
        }
        // Measure the actual rounded placement, rather than assuming a perfect
        // unit box. Both scans are cold and independently work-limited.
        const auto placed = scene::measureSceneGeometryBounds(outcome.scene, *fit);
        if (!placed || !*placed) {
            std::fprintf(stderr, "[asset_load] '%s': placed bounds rejected\n", path.c_str());
            return la;
        }
        auto sphere = (**placed).boundingSphere();
        if (!std::isfinite(sphere.radius)) {
            std::fprintf(stderr, "[asset_load] '%s': unrepresentable framing sphere\n", path.c_str());
            return la;
        }
        // A point still gets a small, usable camera distance in this sample.
        sphere.radius = std::max(sphere.radius, 0.01f);
        la.fit = *fit;
        embeddedSources.dismiss();
        la.handle = engine.adopt(outcome.scene);
        la.framingBounds = sphere;
        return la;
    };

    constexpr float kHalfExtent = 1.0f;
    LoadedAsset glb = loadAndAdopt(cli.glbPath, math::vec3(-2.0f, 0.0f, 0.0f), kHalfExtent);
#if MGFX_HAS_USD
    LoadedAsset usdz = cli.useUsd ? loadAndAdopt(cli.usdzPath, math::vec3(+2.0f, 0.0f, 0.0f), kHalfExtent)
                                   : LoadedAsset{};
#else
    LoadedAsset usdz{};
#endif

    if (glb.handle.failedTextureDecodes || usdz.handle.failedTextureDecodes) {
        std::fprintf(stderr,
            "[asset_load] note: %u/%u textures fell back to 1×1 stub (glb/usdz)\n",
            glb.handle.failedTextureDecodes, usdz.handle.failedTextureDecodes);
    }

    // ── Lighting + atmosphere — shared sunset rig (same as engine_minimal) ─
    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.95f, 0.55f, 0.30f);
    atmo.zenithTint    = math::vec3(0.10f, 0.20f, 0.55f);
    atmo.worldRadiance = 0.7f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind     = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(0.4f, -1.0f, -0.4f);
    reg.slots[0].color    = math::vec3(1.0f, 0.96f, 0.88f);
    reg.slots[0].radiance = 4.0f;
    reg.slots[1].kind     = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = math::vec3(-0.5f, -0.3f, 0.6f);
    reg.slots[1].color    = math::vec3(0.55f, 0.70f, 1.0f);
    reg.slots[1].radiance = 1.0f;
    reg.activeCount = 2;
    // Apply the geometry's uniform placement to copies of authored lights.
    // Range and area dimensions scale geometrically; radiance is unchanged.
    const auto mergePlacedLights = [&](const LoadedAsset& asset, const char* name) -> std::uint32_t {
        const auto snapshot = reg.snapshot();
        const std::size_t remaining = pbr::kMaxLightSlots - snapshot.activeCount;
        if (remaining == 0) return 0;
        std::vector<pbr::LightDescriptor> staged;
        staged.reserve(std::min(asset.handle.lights.size(), remaining));
        std::size_t rejected = 0;
        for (const auto& authored : asset.handle.lights) {
            if (authored.kind == pbr::LightKind::None) continue;
            auto light = authored;
            if (!pbr::placeLightUniform(light, asset.fit[0][0], math::vec3(asset.fit[3]))) {
                ++rejected;
                continue;
            }
            staged.push_back(std::move(light));
            if (staged.size() == remaining) break;
        }
        if (rejected != 0)
            std::fprintf(stderr, "[asset_load] rejected %zu %s scene lights with invalid placement\n",
                         rejected, name);
        return reg.merge(staged);
    };
    const auto mGlb  = mergePlacedLights(glb, "GLB");
    const auto mUsdz = mergePlacedLights(usdz, "USDZ");
    if (mGlb || mUsdz) {
        std::printf("[asset_load] merged %u GLB + %u USDZ scene lights into registry\n",
                    mGlb, mUsdz);
    }
    engine.setLights(reg);

    // Empty/failed slots do not pull the camera away from the loaded subject.
    std::optional<math::BoundingSphere> subjects = glb.framingBounds;
    if (usdz.framingBounds)
        subjects = subjects ? math::mergeBoundingSpheres(*subjects, *usdz.framingBounds)
                            : *usdz.framingBounds;
    Camera cam{
        .eye      = math::vec3(0.0f, 1.5f, 6.5f),
        .target   = math::vec3(0.0f),
        .fovYRad  = math::radians(50.0f),
    };

    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;
        const float th = float(t) * 0.25f;
        Camera orbit = cam;
        orbit.eye = orbit.target + math::vec3(std::sin(th), 1.5f / 6.5f, std::cos(th));
        const auto [width, height] = ctx.framebufferSize();
        if (subjects && width > 0 && height > 0) {
            if (const auto framed = fitCameraToSphere(orbit, *subjects, float(width) / float(height)))
                cam = *framed;
        }

        engine.runFrame(cam, [&](Drawable& d) {
            drawHandle(d, glb.handle,  glb.fit);
            drawHandle(d, usdz.handle, usdz.fit);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[asset_load] fatal: %s\n", e.what());
    return 1;
}
