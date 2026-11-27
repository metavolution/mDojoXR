// demo/asset_grid/main.cpp — 4×4 grid of loaded GLB / USDZ / USDC assets.
//
// ─── PURPOSE ──────────────────────────────────────────────────────────────
// Sibling to `mgfx_demo_asset_load` (which loads one GLB + one USDZ) and
// to `mgfx_demo_procedural_grid` / `mgfx_demo_translucent_grid` (4×4 grids
// of host-authored materials). This demo composes both: a 4×4 grid where
// every cell is an *asset-loaded* scene from disk, fanned across formats
// and content categories so the loader is exercised at scale in one boot:
//
//   Row 0 — glTF binary  (.glb)  lightsabers
//   Row 1 — USD package  (.usdz) lightsabers (same content, different format)
//   Row 2 — drones + USDC + glTF text (.glb / .usdc / .gltf)
//   Row 3 — rooms + character (.glb / .usdz / .usdc)
//
// All sixteen assets live under `mGFX/assets/gfx-assets/` (the `mGFX/`
// project's own asset tree, not the parent DojoXRCpp tree). The path is
// resolved at compile time via `MGFX_DEMO_ASSET_DIR` so the demo runs from
// any working directory.
//
// ─── FAILURE-MODE DESIGN ──────────────────────────────────────────────────
// Loading 16 assets in one boot is a real test of the loader's resilience.
// Any cell whose `loader.loadAsset(...)` reports `success = false` (file
// missing, decode error, format unsupported) is replaced with a red-tinted
// procedural cube placeholder so the failure is visible — never a silent
// empty cell. Per-cell load timing and triangle counts are printed to
// stdout at boot, so a slow-loading asset is identifiable.
//
// ─── TIER STORY ───────────────────────────────────────────────────────────
//   --quality=high     shadows + bloom + envIBL on; refraction off.
//                      Most assets read cleanly here — albedo + normal +
//                      occlusion textures are honoured.
//   --quality=ultra    adds GTAO + SSR + volumetric + refraction + FXAA;
//                      assets with translucent materials (saber blades)
//                      get the full transmission/IoR pipeline if they
//                      authored ior > 1.001 + transmission > 0.
//
// CLI:
//   --quality=<basic|standard|high|ultra>
//   --asset-dir=<path>          override the compile-time MGFX_DEMO_ASSET_DIR
//                               (assumes the curated 16-cell layout — assets
//                                must exist at the hard-coded relative paths)
//   --asset-glob=<dir>          discovery mode: recursively scan `dir` for
//                               .glb / .usdz / .usdc / .gltf, filter out
//                               files above the per-asset size budget, sort
//                               ascending by size, take up to 16. Replaces
//                               the curated cell table. Useful when the
//                               asset tree changes — the demo adapts.
//

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>

#include "mgfx/Engine.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/UniversalAssetLoader.h"
#include "mgfx/scene/asset_inspect/AutoFit.h"
#include "mgfx/scene/gltf/GLTFLoader.h"
#if MGFX_HAS_USD
#  include "mgfx/scene/usd/USDLoader.h"
#endif

using namespace mgfx;
using mgfx::scene::asset_inspect::autoFitMatrix;
using mgfx::scene::asset_inspect::autoFitErrorMessage;
using mgfx::scene::asset_inspect::tryComputeAutoFit;

namespace {

// ─── Cell layout ──────────────────────────────────────────────────────────
// 4×4 grid centred at z=0 with row 0 at the top (largest +y). Spacing is
// chosen so per-cell half-extent 0.55 (the fitMatrix target) leaves a
// breathing gap of 0.40 between adjacent cells.
constexpr float kCellSpacing    = 1.50f;
constexpr float kCellHalfExtent = 0.55f;

math::vec3 cellPosition(int row, int col) {
    const float xStart = -1.5f * kCellSpacing;          // col 0  →  -2.25
    const float yStart = +1.5f * kCellSpacing;          // row 0  →  +2.25
    return math::vec3(xStart + static_cast<float>(col) * kCellSpacing,
                       yStart - static_cast<float>(row) * kCellSpacing,
                       0.0f);
}

// ─── Cell entry — runtime-populated, not constexpr ────────────────────────
// Was a `std::array<CellEntry, 16>` of `const char*` literals; now a
// runtime vector so `--asset-glob=` can populate it from the filesystem.
// We always normalise to *exactly 16* entries — extra slots get an empty
// relPath, which the loader loop treats as "skip + show fallback cube".
struct CellEntry {
    std::string relPath;     // relative to assetDir; empty = unused slot
    std::string label;       // shown in the legend ("—" for unused slot)
};

constexpr std::size_t kCellCount = 16;
// Per-asset size budget. luke_skywalkers_lightsaber.glb at 32 MB just fits;
// the legacy 175-320 MB drone variants and room11k.glb are filtered out.
constexpr std::uint64_t kPerAssetSizeBudget = 50ull * 1024ull * 1024ull;

// Curated 16-cell default. Tracks the canonical layout under
// `mGFX/assets/gfx-assets/`:  sabers/, characters/, enemy-drones/, rooms/.
// Two slots are left empty on purpose — only three GLB sabers + two USDZ
// sabers + one archon + one SC2Artanis exist there, which leaves the
// "fourth USDZ saber" and "second character" cells without source assets.
// The empty cells render as the red fallback cube; that's a deliberate
// signal that this layout is *prescribed* (not just whatever happens to
// fit) — `--asset-glob=` is the right knob when the asset tree changes
// under you.
std::vector<CellEntry> curatedCells() {
    return {
        // Row 0 — glTF binary lightsabers
        {"sabers/obiwan_lightsaber_solo.glb",      "obiwan-solo.glb"     },
        {"sabers/obi_wans_light_saber.glb",        "obi-wan-saber.glb"   },
        {"sabers/luke_skywalkers_lightsaber.glb",  "luke-saber.glb"      },
        {"",                                        "—"                   },
        // Row 1 — USDZ lightsabers
        {"sabers/Obi-Wans_LightSaber.usdz",        "obi-wan-saber.usdz"  },
        {"sabers/LightSaber.usdz",                 "saber.usdz"          },
        {"",                                        "—"                   },
        {"",                                        "—"                   },
        // Row 2 — drones + USDC + plain glTF
        {"enemy-drones/drone1.glb",                "drone1.glb"          },
        {"enemy-drones/old/drone1-noTextures.glb", "drone1-no-tex.glb"   },
        {"enemy-drones/drone.usdc",                "drone.usdc"          },
        {"characters/archon/archon.gltf",          "archon.gltf"         },
        // Row 3 — rooms + character
        {"characters/SC2Artanis.usdz",             "sc2-artanis.usdz"    },
        {"rooms/room01-complete.glb",              "room01-complete.glb" },
        {"rooms/old/room01.glb",                   "room01-legacy.glb"   },
        {"rooms/room01.usdc",                      "room01.usdc"         },
    };
}

// Recursive directory glob — picks up the four extensions our loader
// recognises, filters by per-asset size budget, sorts ascending by size
// (smaller first → faster boot), takes up to `kCellCount`. Returns paths
// *relative* to `dir` so they slot into the `assetDir + relPath` join the
// rest of the demo already does.
std::vector<CellEntry> globCells(const std::string& dir) {
    namespace fs = std::filesystem;
    struct Found { std::string rel; std::uint64_t size; };
    std::vector<Found> found;
    std::error_code ec;
    fs::path root(dir);
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
        std::fprintf(stderr,
            "[asset_grid] --asset-glob: '%s' is not a directory\n",
            dir.c_str());
        return {};
    }
    for (auto it = fs::recursive_directory_iterator(root, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec || !it->is_regular_file(ec) || ec) { ec.clear(); continue; }
        const std::string ext = it->path().extension().string();
        if (ext != ".glb" && ext != ".usdz"
         && ext != ".usdc" && ext != ".gltf") continue;
        const auto sz = it->file_size(ec); if (ec) { ec.clear(); continue; }
        if (sz > kPerAssetSizeBudget) continue;
        found.push_back({fs::relative(it->path(), root).string(), sz});
    }
    std::sort(found.begin(), found.end(),
                [](const Found& a, const Found& b) { return a.size < b.size; });
    if (found.size() > kCellCount) found.resize(kCellCount);
    std::vector<CellEntry> cells;
    cells.reserve(found.size());
    for (auto& f : found) {
        // Capture basename BEFORE moving f.rel — std::move'ing from f.rel
        // first would leave an empty string for the label evaluator.
        std::string label = fs::path(f.rel).filename().string();
        cells.push_back({std::move(f.rel), std::move(label)});
    }
    return cells;
}

struct CliArgs {
    std::string assetDir = []() {
#ifdef MGFX_DEMO_ASSET_DIR
        return std::string(MGFX_DEMO_ASSET_DIR);
#else
        return std::string("assets/gfx-assets");
#endif
    }();
    std::string assetGlob;   // empty = use curated cells; non-empty = glob it
};

CliArgs parseAssetArgs(int argc, char** argv) {
    CliArgs c;
    for (int i = 1; i < argc; ++i) {
        std::string_view s = argv[i];
        constexpr std::string_view kAd = "--asset-dir=";
        constexpr std::string_view kAg = "--asset-glob=";
        if      (s.starts_with(kAd)) c.assetDir  = std::string(s.substr(kAd.size()));
        else if (s.starts_with(kAg)) c.assetGlob = std::string(s.substr(kAg.size()));
    }
    if (!c.assetDir.empty()  && c.assetDir.back()  != '/') c.assetDir  += '/';
    if (!c.assetGlob.empty() && c.assetGlob.back() != '/') c.assetGlob += '/';
    return c;
}

// Auto-fit (PCA-orient + label-keyed override table) lives in
// `mgfx::scene::asset_inspect::{tryComputeAutoFit, autoFitMatrix}`
// — see `mgfx/scene/asset_inspect/AutoFit.h` for the mental model. Pulled
// in via the `using` aliases above.

void drawHandle(Drawable& d, const scene::SceneHandle& h, const math::mat4& fit) {
    scene::drawSceneHandle(d, h, fit);
}

}  // anonymous namespace

int main(int argc, char** argv) try {
    // ─── 1. Render quality + engine ────────────────────────────────────────
    RenderQuality quality = RenderQuality::high();
    const auto qualityParse = quality.parseFromArgvDetailed(argc, argv);
    if (!qualityParse.success) {
        std::fprintf(stderr, "Render quality: %s\n", qualityParse.diagnostic.message.c_str());
        return 2;
    }
    const CliArgs cli = parseAssetArgs(argc, argv);

    // Build the working cell list. Glob mode wins when supplied; otherwise
    // the curated 16-cell default. Either way, pad to exactly kCellCount
    // entries (empty `relPath` = unused slot, fallback cube renders there).
    const bool useGlob = !cli.assetGlob.empty();
    const std::string& assetDir = useGlob ? cli.assetGlob : cli.assetDir;
    std::vector<CellEntry> cellTable = useGlob
        ? globCells(cli.assetGlob)
        : curatedCells();
    while (cellTable.size() < kCellCount) cellTable.push_back({"", "—"});
    if (cellTable.size() > kCellCount) cellTable.resize(kCellCount);

    Engine::Config cfg{};
    cfg.quality                  = quality;
    cfg;
    cfg.validateShaderContract   = true;
    // Default `maxMaterials = 64` is sized for a single small scene. With
    // 16 assets each authoring up to 8 materials we'd hit ~128 — bump to
    // 256 with comfortable headroom for the fallback-cube and any
    // future per-cell additions.
    cfg.maxMaterials             = 256;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir          = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath                 = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight          = 18.0f;
#endif

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, cfg);

    // ─── 2. Loader registration ───────────────────────────────────────────
    scene::UniversalAssetLoader loader;
    loader.registerFormatLoader(std::make_unique<scene::gltf::GLTFLoader>());
#if MGFX_HAS_USD
    loader.registerFormatLoader(std::make_unique<scene::usd::USDLoader>());
#endif

    // ─── 3. Procedural fallback for failed loads ──────────────────────────
    // A small red cube tells the eye "this slot tried to load and failed"
    // without leaving an empty hole in the grid. The cube is reused across
    // however many cells failed; only one mesh + one material is allocated.
    vk::Mesh fallbackMesh = vk::Mesh::makeCube(engine.context());
    pbr::Material fallbackMat{};
    fallbackMat.baseColorFactor = math::vec4(0.65f, 0.10f, 0.10f, 1.0f);
    fallbackMat.metallic        = 0.0f;
    fallbackMat.roughness       = 0.55f;
    const MaterialHandle hFallback = engine.materials()->createMaterial(fallbackMat);

    // ─── 4. Load all 16 cells ─────────────────────────────────────────────
    struct LoadedCell {
        scene::SceneHandle handle;
        math::mat4         fit         = math::mat4(1.0f);
        bool               loaded      = false;
        std::string        label       = "—";
        std::uint64_t      triangles   = 0;
    };
    std::array<LoadedCell, kCellCount> cells;

    std::printf("[asset_grid] loading %zu assets from '%s' (%s)\n",
                kCellCount, assetDir.c_str(),
                useGlob ? "glob mode" : "curated cells");
    int okCount = 0;
    for (std::size_t i = 0; i < cellTable.size(); ++i) {
        const int row = static_cast<int>(i / 4);
        const int col = static_cast<int>(i % 4);
        const auto& entry = cellTable[i];
        cells[i].label = entry.label;

        // Empty `relPath` = padded slot from glob-found-fewer-than-16; skip
        // the load entirely and let the fallback cube render below.
        if (entry.relPath.empty()) continue;

        const std::string fullPath = assetDir + entry.relPath;
        const auto t0 = std::chrono::steady_clock::now();
        auto outcome  = loader.loadAsset(fullPath);
        scene::EmbeddedSceneSourcesGuard embeddedSources(outcome.scene);
        const auto dt = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t0).count();
        if (!outcome.success) {
            std::fprintf(stderr,
                "[asset_grid] cell (%d,%d) %s : load FAILED — fallback cube\n",
                row, col, entry.label.c_str());
            continue;
        }
        // Check CPU positions/transforms here; adoption validates GPU payloads.
        const auto result = tryComputeAutoFit(outcome.scene, entry.label, kCellHalfExtent);
        if (!result) {
            std::fprintf(stderr,
                "[asset_grid] cell (%d,%d) %s : fit FAILED (%s) — fallback cube\n",
                row, col, entry.label.c_str(), autoFitErrorMessage(result.error()));
            continue;
        }
        const auto& af = *result;
        const auto triangles = outcome.scene.triangleCount();
        const auto fit = autoFitMatrix(af, cellPosition(row, col));
        embeddedSources.dismiss();
        auto handle = engine.adopt(outcome.scene);
        cells[i].fit = fit;
        cells[i].handle = std::move(handle);
        cells[i].triangles = triangles;
        cells[i].loaded = true;
        ++okCount;
        // Compact auto-fit signature: [U]pright applied, [P]ca skipped,
        // [R]otation override, [A]xis-scale override, [M]ultiplier override.
        // Each letter prints if its flag fired, '.' otherwise. pcaY is the
        // y-component of the dominant variance direction (1 = perfectly
        // upright before correction, 0 = horizontal, -1 = upside down
        // before sign canonicalisation). Numbers like `pcaY=0.04` for a
        // saber stored sideways are exactly the case the upright pass
        // catches.
        const char sigU = af.appliedUpright       ? 'U' : '.';
        const char sigP = af.skippedPca           ? 'P' : '.';
        const char sigR = af.appliedExtraRot      ? 'R' : '.';
        const char sigA = af.appliedAxisScale     ? 'A' : '.';
        const char sigM = af.appliedExtraScaleMul ? 'M' : '.';
        std::printf("[asset_grid] cell (%d,%d) %-26s  %5.1f ms  %5zu objs / %5zu meshes / %6llu tris  fit=[%c%c%c%c%c] pcaY=%+.2f%s\n",
                    row, col, entry.label.c_str(), dt,
                    cells[i].handle.objects.size(),
                    cells[i].handle.meshes.size(),
                    static_cast<unsigned long long>(cells[i].triangles),
                    sigU, sigP, sigR, sigA, sigM, af.pcaYDot,
                    cells[i].handle.failedTextureDecodes
                        ? "  (some textures stubbed)" : "");
    }
    std::printf("[asset_grid] %d / %zu assets loaded successfully\n",
                okCount, kCellCount);

    // ─── 5. Atmosphere + lights ───────────────────────────────────────────
    // Calm cool-grey studio atmosphere. The grid is mostly opaque assets;
    // a sunset rig would tint everything orange. A neutral mid-key-tone
    // atmosphere lets material colors read truthfully.
    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.32f, 0.36f, 0.42f);
    atmo.zenithTint    = math::vec3(0.10f, 0.13f, 0.20f);
    atmo.worldRadiance = 0.55f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind                = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(-0.40f, -1.00f, -0.35f);
    reg.slots[0].color               = math::vec3(1.00f, 0.96f, 0.88f);
    reg.slots[0].radiance            = 3.4f;
    reg.slots[0].castsShadow         = true;
    reg.slots[1].kind                = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = math::vec3(0.55f, -0.20f, 0.55f);
    reg.slots[1].color               = math::vec3(0.55f, 0.72f, 1.00f);
    reg.slots[1].radiance            = 1.0f;
    reg.activeCount = 2;
    engine.setLights(reg);

    // ─── 6. Camera + legend ──────────────────────────────────────────────
    Camera cam{
        .eye      = math::vec3(0.0f, 0.30f, 6.5f),
        .target   = math::vec3(0.0f, 0.10f, 0.0f),
        .fovYRad  = math::radians(46.0f),
    };

    // Header banner — single line at the top-left with the resolved tier
    // and loaded-count summary. The bulk per-row legend that lived here
    // before has been replaced by per-cell labels rendered next to each
    // asset (see render loop below).
    char headerBuf[160];
    std::snprintf(headerBuf, sizeof(headerBuf),
        "RenderQuality: %s   |   loaded: %d/%zu   |   %s",
        qualityTierName(quality.tier), okCount, kCellCount,
        useGlob ? "glob mode" : "curated cells");
    const std::string header = headerBuf;

    // Per-cell label world-space anchor — sits just below each cell's
    // visual footprint (kCellHalfExtent below the cell-centre Y). The
    // engine's `projectToScreen` maps this 3D anchor to screen pixels
    // each frame so the label tracks the asset under the orbiting camera.
    constexpr float kLabelDropBelowCell = 0.10f;
    auto labelAnchor = [](int row, int col) {
        math::vec3 p = cellPosition(row, col);
        p.y -= (kCellHalfExtent + kLabelDropBelowCell);
        return p;
    };

    // Per-cell label string — filename for loaded cells, "—" placeholder
    // for unused cells, "(failed)" for cells whose load or fit failed.
    auto labelText = [&](std::size_t i) -> std::string {
        if (cells[i].loaded)             return cells[i].label;
        if (cellTable[i].relPath.empty())return cells[i].label;          // "—"
        return std::string("✗ ") + cells[i].label + " (failed)";
    };

    // ─── 7. Render loop — slow yaw orbit so partial-occlusion regions ─────
    //                       become visible from each side over time.
    double t = 0.0;
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        t += 1.0 / 60.0;
        const float r  = 7.5f;
        const float th = float(t) * 0.18f;
        cam.eye = math::vec3(std::sin(th) * r, 1.20f, std::cos(th) * r);

        engine.runFrame(cam, [&](Drawable& d) {
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const int row = static_cast<int>(i / 4);
                const int col = static_cast<int>(i % 4);
                if (cells[i].loaded) {
                    drawHandle(d, cells[i].handle, cells[i].fit);
                } else {
                    math::mat4 M = glm::translate(math::mat4(1.0f),
                                                    cellPosition(row, col));
                    M = glm::scale(M, math::vec3(kCellHalfExtent));
                    d.draw(fallbackMesh, hFallback, M);
                }
            }
            // Per-cell labels: project the world-space anchor through
            // the engine's view·projection (`projectToScreen` returns
            // nullopt for points behind the camera so we silently skip
            // off-screen labels). Centred horizontally under the cell —
            // the label-text width estimate uses the 16 px font height
            // and a coarse 0.55× width-per-glyph factor, accurate enough
            // for visual centering.
            constexpr float kLabelPx     = 16.0f;
            constexpr float kGlyphAdvPx  = kLabelPx * 0.55f;
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const int row = static_cast<int>(i / 4);
                const int col = static_cast<int>(i % 4);
                const auto pix = engine.projectToScreen(labelAnchor(row, col));
                if (!pix) continue;
                const std::string txt = labelText(i);
                const float widthPx    = static_cast<float>(txt.size()) * kGlyphAdvPx;
                const math::vec2 anchor(pix->x - widthPx * 0.5f, pix->y);
                d.drawText(txt, anchor, kLabelPx);
            }
            d.drawText(header, math::vec2(16.0f, 14.0f), 16.0f);
        });
    }
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx asset_grid demo] fatal: %s\n", e.what());
    return 1;
}
