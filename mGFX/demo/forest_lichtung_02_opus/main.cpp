// ============================================================================
// Forest Lichtung 02 "Opus" — playable desktop room
// ----------------------------------------------------------------------------
// Host responsibilities only: input, camera (terrain following), the fixed-step
// clock of the optional petal flurry, capture and bounded profiling. Fields,
// ecology and meshes come from 3dEpiSculpTMorph/forest_opus (renderer free);
// ForestOpusRenderBridge adapts them to mGFX; mGFX owns rendering, wind sway,
// completion and capture. Flower glow is a presentation observation of the
// same clock; it never mutates the ecosystem.
//
// Biomes: --biome lichtung (reference granite meadow, default) | mediterranean
//         | alpine | heath | dune.  N cycles biomes at runtime (regenerates).
// Seasons: --season S (0..1; default = biome), T steps the season (data-only:
//          phenology re-assembles the static arena, no regeneration), Y toggles
//          continuous seasonal progression (--season-rate R).
// Flurry: --petals N (F toggles 6000), --flurry-backend auto|opencl|cpu
//         (transactional OpenCL GPU / CPU-reference producer).
// Pollinators: --pollinators N (default 128; B toggles 128/0).
// LOD: distant herbs/grass become impostor cards with thinning (L toggles,
//      --no-lod, --lod-radius R). Wind gust fronts: --no-gusts.
// Controls: WASD walk, Shift run, right-drag look, F petal flurry, B pollinators,
//           G glow, T season step, Y season cycle, N biome, L LOD, P pause,
//           R reset, Space capture, Esc.
// ============================================================================
#include "ForestOpusBiome.h"
#include "ForestOpusEcology.h"
#include "ForestOpusFields.h"
#include "ForestOpusFlurry.h"
#include "ForestOpusFlurryProducer.h"
#include "ForestOpusPhenology.h"
#include "ForestOpusPollinators.h"
#include "ForestOpusRenderBridge.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <mgfx/RenderTelemetry.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using namespace mgfx;
namespace fo = epi_sculpt::forest_opus;

double milliseconds(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Options {
    int width = 1280, height = 720, frames = 0, warmup = 120;
    bool uncapped = false, scripted = false, validation = false, autoExposure = false, fullscreen = false;
    double seconds = 0.0, captureSecond = -1.0;
    bool glow = true, lod = true, gusts = true;
    bool inspection = false, fullSeedHeads = false;
    bool referenceLighting = false;
    float inspectionZ = -32.0f;
    float ambientStrength = 0.6f;
    std::vector<std::string> hiddenSlots;
    std::uint32_t petals = 0;       // flurry off by default: rooted flowers are the accent
    std::uint32_t pollinators = 128;// Wave 4A: Bee / Butterfly / Dragonfly guild flock
    std::uint32_t seed = 0;         // 0 = authored defaults
    float exposure = 0.0f;          // 0 = biome light recipe
    float season = -1.0f;           // <0 = biome default phase
    float seasonRate = 0.0f;        // >0 = continuous season cycle rate (phase/sec)
    float lodRadius = 0.0f;         // 0 = LodConfig default
    std::string quality = "basic";
    std::string biome = "lichtung";
    std::string flurryBackend = "auto";
    std::filesystem::path report, capture;
};

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string {
            if (++i >= argc) throw std::runtime_error("Missing value for " + a);
            return argv[i];
        };
        if (a == "--width") o.width = std::stoi(value());
        else if (a == "--height") o.height = std::stoi(value());
        else if (a == "--frames") o.frames = std::stoi(value());
        else if (a == "--warmup") o.warmup = std::stoi(value());
        else if (a == "--report") o.report = value();
        else if (a == "--capture") o.capture = value();
        else if (a == "--seconds") o.seconds = std::stod(value());
        else if (a == "--capture-second") o.captureSecond = std::stod(value());
        else if (a == "--fullscreen") o.fullscreen = true;
        else if (a == "--petals") o.petals = static_cast<std::uint32_t>(std::stoul(value()));
        else if (a == "--pollinators") o.pollinators = static_cast<std::uint32_t>(std::stoul(value()));
        else if (a == "--flurry-backend") o.flurryBackend = value();
        else if (a == "--seed") o.seed = static_cast<std::uint32_t>(std::stoul(value()));
        else if (a == "--exposure") o.exposure = std::stof(value());
        else if (a == "--quality") o.quality = value();
        else if (a == "--biome") o.biome = value();
        else if (a == "--season") o.season = std::stof(value());
        else if (a == "--season-rate") o.seasonRate = std::stof(value());
        else if (a == "--lod-radius") o.lodRadius = std::stof(value());
        else if (a == "--no-lod") o.lod = false;
        else if (a == "--no-gusts") o.gusts = false;
        else if (a == "--no-glow") o.glow = false;
        else if (a == "--uncapped") o.uncapped = true;
        else if (a == "--ambient-strength") o.ambientStrength = std::stof(value());
        else if (a == "--reference-lighting") o.referenceLighting = true;
        else if (a == "--full-seed-heads") o.fullSeedHeads = true;
        else if (a == "--inspection-z") o.inspectionZ = std::stof(value());
        else if (a == "--inspection") o.inspection = true;
        else if (a == "--hide-slot") o.hiddenSlots.push_back(value());
        else if (a == "--scripted") o.scripted = true;
        else if (a == "--validation") o.validation = true;
        else if (a == "--auto-exposure") o.autoExposure = true;
        else if (a == "--help") {
            std::cout << "Forest Lichtung 02 Opus: WASD walk, Shift run, right-drag look, F petals, B pollinators, G glow,\n"
                         "T season step, Y season cycle, N biome, L LOD, P pause, R reset, Space capture, Esc exit.\n"
                         "--biome lichtung|mediterranean|alpine|heath|dune --season S(0..1) --season-rate R\n"
                         "--width W --height H --quality basic|standard|high --exposure E (default: biome) --seed N\n"
                         "--no-lod --lod-radius R --no-gusts\n"
                         "--reference-lighting (fixed diffuse reference) --ambient-strength S (0..1; default 0.6)\n"
                         "--full-seed-heads (reference geometry) --inspection-z Z (path camera location)\n"
                         "--inspection (fixed camera, paused domain, wind off) --hide-slot NAME (repeatable diagnostic)\n"
                         "--petals N (0 = off; F toggles 6000) --pollinators N (default 128; B toggles) --flurry-backend auto|opencl|cpu\n"
                         "--no-glow --frames N --seconds S --capture-second S --fullscreen --warmup N --uncapped --scripted --report FILE --capture PNG --auto-exposure --validation\n";
            std::exit(0);
        } else throw std::runtime_error("Unknown option: " + a);
    }
    if (o.width < 320 || o.width > 7680 || o.height < 240 || o.height > 4320 || o.frames < 0 || o.warmup < 0
        || o.petals > fo::ForestOpusRenderBridge::kMaxPetals
        || o.pollinators > fo::ForestOpusRenderBridge::kMaxPollinators
        || !(o.exposure >= 0.0f && o.exposure < 64.0f)
        || o.season > 1.0f || !(o.seasonRate >= 0.0f && o.seasonRate <= 2.0f)
        || !(o.lodRadius >= 0.0f && o.lodRadius < 200.0f))
        throw std::runtime_error("Invalid option bounds");
    if (!std::isfinite(o.seconds) || o.seconds < 0.0 || !std::isfinite(o.captureSecond)
        || (o.captureSecond < 0.0 && o.captureSecond != -1.0) || (o.captureSecond >= 0.0 && o.capture.empty())
        || (o.seconds > 0.0 && o.captureSecond >= o.seconds))
        throw std::runtime_error("Invalid --seconds or --capture-second");
    if ((!o.capture.empty() && (std::filesystem::exists(o.capture) || std::filesystem::exists(o.capture.string() + ".json")))
        || (!o.report.empty() && std::filesystem::exists(o.report)))
        throw std::runtime_error("Capture, capture metadata, or report path already exists");
    if (!o.capture.empty() && !o.report.empty()) {
        const auto report = std::filesystem::absolute(o.report).lexically_normal();
        const auto capture = std::filesystem::absolute(o.capture).lexically_normal();
        if (report == capture || report == std::filesystem::path(capture.string() + ".json"))
            throw std::runtime_error("Capture, metadata and report paths must be distinct");
    }
    if (o.quality != "basic" && o.quality != "standard" && o.quality != "high")
        throw std::runtime_error("--quality must be basic, standard or high");
    if (o.flurryBackend != "auto" && o.flurryBackend != "opencl" && o.flurryBackend != "cpu")
        throw std::runtime_error("--flurry-backend must be auto, opencl or cpu");
    if (!std::isfinite(o.ambientStrength) || o.ambientStrength < 0.0f || o.ambientStrength > 1.0f)
        throw std::runtime_error("--ambient-strength must be finite and in [0,1]");
    if (!std::isfinite(o.inspectionZ) || o.inspectionZ < -35.0f || o.inspectionZ > 35.0f)
        throw std::runtime_error("--inspection-z must be finite and in [-35,35]");
    if (o.inspection && o.scripted) throw std::runtime_error("--inspection and --scripted are mutually exclusive");
    return o;
}

fo::FlurryBackendRequest parseFlurryBackend(const std::string& s) {
    if (s == "opencl") return fo::FlurryBackendRequest::OpenClOnly;
    if (s == "cpu") return fo::FlurryBackendRequest::CpuReferenceOnly;
    return fo::FlurryBackendRequest::Auto;
}

void prepareParent(const std::filesystem::path& p) {
    if (!p.parent_path().empty()) std::filesystem::create_directories(p.parent_path());
}
double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[static_cast<std::size_t>(q * static_cast<double>(v.size() - 1))];
}
void appendSample(std::vector<double>& v, double x) {
    if (v.size() >= 4096) v.erase(v.begin(), v.begin() + 2048);
    v.push_back(x);
}
} // namespace

int main(int argc, char** argv) try {
    const Options options = parse(argc, argv);
    const auto startup = Clock::now();
    const fo::FlurryBackendRequest requestedFlurryBackend = parseFlurryBackend(options.flurryBackend);

    // ── native presentation ─────────────────────────────────────────────────
    std::filesystem::path shaders = MGFX_FOREST_SHADER_DIR;
    const auto executableShaders = std::filesystem::absolute(argv[0]).parent_path() / "shaders";
    if (std::filesystem::is_directory(executableShaders)) shaders = executableShaders;
    vk::Context ctx(vk::Context::CreateInfo{
        .width = options.width,
        .height = options.height,
        .title = "Forest Lichtung 02 Opus",
        .enableValidation = options.validation,
        .desktopFullscreenWindowed = options.fullscreen,
        .preferX11CurrentMode = options.fullscreen,
        .shaderBinaryDirectory = shaders,
    });
    vk::Swapchain swap(ctx, vk::Swapchain::CreateInfo{.preferImmediate = options.uncapped});
    constexpr std::uint32_t kFramesInFlight = 2;
    vk::FrameLoop loop(ctx, swap, vk::FrameLoop::CreateInfo{.framesInFlight = kFramesInFlight});

    // Declare device owners before the bridge so its GPU resources die first,
    // including during exception unwinding.
    // ── 1-3: biome -> fields -> ecology/community -> flurry & pollinators ───
    // Regenerable as a unit (N cycles biomes). Exposure is construction-time
    // engine config, so it follows the FIRST biome (or --exposure).
    fo::BiomeSpec biome;
    fo::FieldConfig fieldConfig;
    fo::EcologyConfig ecologyConfig;
    fo::FieldGrid grid;
    fo::Ecosystem eco;
    fo::HeightRaster raster;
    fo::FlurryConfig flurryConfig;
    fo::ForestOpusFlurryProducer flurryProducer;
    fo::PollinatorConfig pollinatorConfig;
    std::vector<fo::PollinatorAttractor> pollinatorAttractors;
    std::vector<fo::PollinatorState> pollinators;
    std::uint64_t pollinatorRevision = 0;
    const auto dirtyPollinators = [&]() {
        if (pollinatorRevision == std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("Forest Opus pollinator revision exhausted");
        ++pollinatorRevision;
    };
    fo::TerrainSurface surface;
    fo::ForestOpusRenderBridge bridge;
    fo::LodConfig lodConfig;
    lodConfig.enabled = options.lod;
    lodConfig.simplifySeedHeads = !options.fullSeedHeads;
    if (options.lodRadius > 0.0f) {
        const float k = options.lodRadius / lodConfig.nearRadius;
        lodConfig.nearRadius = options.lodRadius;
        lodConfig.thinStart *= k;
        lodConfig.thinEnd *= k;
        lodConfig.dropRadius *= k;
    }
    bridge.setLodConfig(lodConfig);
    double generationMs = 0.0;
    std::uint32_t petalCount = options.petals;
    std::uint32_t pollinatorCount = options.pollinators;
    const auto configureFlurryForBiome = [&]() {
        flurryConfig = fo::FlurryConfig{};
        flurryConfig.seed = fieldConfig.seed ^ 0xF10447u;
        flurryConfig.spawnHalfExtent = fieldConfig.worldHalfExtent * 0.80f;
        const fo::V3 wd = fo::normalize({biome.light.windDirection.x, 0.0f, biome.light.windDirection.z}, {1.0f, 0.0f, 0.0f});
        const float ws = std::max(0.6f, biome.light.windSpeed);
        flurryConfig.windAmbient = {wd.x * ws * 0.65f, -0.08f, wd.z * ws * 0.65f};
        flurryConfig.turbulenceAmplitude = 0.85f * ws;
    };
    const auto generateScene = [&](const std::string& biomeName, float season) {
        const auto t0 = Clock::now();
        biome = fo::biomeByName(biomeName);
        if (!options.gusts) biome.light.windGusts = false;
        fieldConfig = fo::FieldConfig{};
        ecologyConfig = fo::EcologyConfig{};
        if (options.seed != 0) {
            fieldConfig.seed = fo::hash32(options.seed);
            ecologyConfig.seed = fo::hash32(options.seed ^ 0xEC0u);
        }
        fo::applyBiomeToFieldConfig(fieldConfig, biome);
        grid = fo::generateFieldGrid(fieldConfig);
        eco = fo::synthesizeEcosystem(grid, biome, ecologyConfig);
        surface = fo::TerrainSurface(grid);
        if (surface.empty()) throw std::runtime_error("Invalid final terrain surface");
        fo::attachVegetationToSurface(eco, surface);
        raster = fo::makeHeightRaster(surface);
        if (!raster.valid()) throw std::runtime_error("Invalid final terrain contact raster");
        configureFlurryForBiome();
        if (!flurryProducer.reset(petalCount, flurryConfig, raster, requestedFlurryBackend))
            throw std::runtime_error("Flurry scene configuration failed: " + flurryProducer.lastError());
        bridge.build(grid, surface, eco, biome, season);
        for (const auto& slot : options.hiddenSlots)
            if (!bridge.setSlotVisible(slot, false)) throw std::runtime_error("Unknown --hide-slot: " + slot);
        pollinatorConfig.seed = fieldConfig.seed ^ 0xB0111Eu;
        pollinatorAttractors = fo::buildPollinatorAttractors(grid, surface, eco, biome, bridge.season(), 0.0f);
        dirtyPollinators();
        pollinators = fo::initializePollinators(pollinatorCount, grid, surface, eco, biome, bridge.season(), pollinatorConfig);
        generationMs = milliseconds(t0);
        std::cout << "Forest Opus ecosystem [" << biome.name << "] (" << generationMs << " ms):";
        for (std::size_t l = 0; l < fo::kLayerCount; ++l)
            std::cout << ' ' << fo::layerName(static_cast<fo::Layer>(l)) << '=' << eco.counts[l];
        std::cout << "\nSpecies:";
        for (std::size_t s = 0; s < biome.species.size(); ++s)
            std::cout << ' ' << biome.species[s].name << '=' << (s < eco.speciesCounts.size() ? eco.speciesCounts[s] : 0u);
        std::cout << "\nSeason " << bridge.season() << " (" << fo::seasonLabel(bridge.season()) << "), static instances "
                  << bridge.metrics().staticInstances << ", triangles/frame ~" << bridge.metrics().submittedTriangles
                  << " (all-near " << bridge.metrics().allNearTriangles << "), mesh bytes " << bridge.metrics().meshBytes
                  << ", pollinators " << pollinators.size()
                  << ", flurry backend " << fo::flurryBackendName(flurryProducer.activeBackend()) << '\n';
    };
    std::size_t biomeCount = 0;
    const char* const* biomeList = fo::biomeNames(biomeCount);
    std::size_t biomeIndex = 0;
    for (std::size_t b = 0; b < biomeCount; ++b)
        if (fo::biomeByName(biomeList[b]).name == fo::biomeByName(options.biome).name) biomeIndex = b;
    generateScene(options.biome, options.season);
    const float exposure = options.exposure > 0.0f ? options.exposure : biome.light.exposure;

    Engine::Config config;
    // Each botanical prototype is a retained mesh owner, plus two instance caches.
    // The generic 16-owner default cannot admit this multi-species room. Keep
    // a bounded room budget across biome switches; retain the 256 MiB byte cap.
    config.maxFramePayloadLeases = 256;
    // Two cache owners (static and dynamic) each retain buffer and staging
    // names for both frame slots. Each contributes one copy and one ready pass
    // per frame. The largest callback captures the 32 possible copy regions.
    // Identity is a uint64 decimal value; slot suffix is one digit here.
    config.frameGraphContribution = {
        .extraResources = 2 * kFramesInFlight * 2,
        .extraPasses = 2 * 2,
        .readsPerPass = 1,
        .writesPerPass = 1,
        .nameBytes = sizeof("ForestOpusDynamic.Cache..Propagate.0") - 1
                   + std::numeric_limits<std::uint64_t>::digits10 + 1,
        .callbackBytesPerPass = FrameSlotBufferCache::kMaxUploadRanges * sizeof(VkBufferCopy)
                              + 4 * sizeof(void*),
    };
    config.quality = options.quality == "high" ? RenderQuality::high()
                   : options.quality == "standard" ? RenderQuality::standard() : RenderQuality::basic();
    // Room-authored light ribbons need the existing depth-tested alpha pass in every tier.
    config.quality.translucentEnabled = true;
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
    config.text.fontPath = MGFX_DEMO_FONT_PATH;
    config.gpuPassTimingEnabled = true;
    config.backgroundSkyEnabled = true;
    config.directionalPairLighting = !options.referenceLighting;
    config.directionalPairAmbientStrength = options.referenceLighting ? 0.0f : options.ambientStrength;
    if (config.directionalPairLighting) {
        // This room's bounded lighting has no shadow-map consumer. Resolve
        // ownership before Engine construction, rather than render unused maps.
        config.quality.shadowsEnabled = false;
        config.quality.shadowAtlasEnabled = false;
    }
    config.postProcess.exposure = exposure;
    Engine engine(ctx, swap, loop, config);
    engine.setAutoExposureEnabled(options.autoExposure);

    // Light recipe comes from the biome (reference: clear late-afternoon
    // mountain light; Mediterranean: higher, whiter sun and deeper sky;
    // alpine: thin-air blue; heath: low warm sun; dune: bright haze + wind).
    auto v3 = [](fo::V3 v) { return math::vec3(v.x, v.y, v.z); };
    math::vec3 roomWindVelocity{0.0f};
    const auto applyLight = [&]() {
        const fo::LightRecipe& L = biome.light;
        pbr::Atmosphere atmosphere;
        atmosphere.zenithTint = v3(L.zenith);
        atmosphere.horizonTint = v3(L.horizon);
        atmosphere.groundTint = v3(L.ground);
        atmosphere.worldRadiance = L.skyRadiance;
        engine.setAtmosphere(atmosphere);
        pbr::LightSourceRegistry lights;
        lights.slots[0].kind = pbr::LightKind::Directional;
        lights.slots[0].positionOrDirection = glm::normalize(v3(L.sunDirection));
        lights.slots[0].color = v3(L.sunColor);
        lights.slots[0].radiance = L.sunRadiance;
        lights.slots[1].kind = pbr::LightKind::Directional;
        lights.slots[1].positionOrDirection = glm::normalize(v3(L.fillDirection));
        lights.slots[1].color = v3(L.fillColor);
        lights.slots[1].radiance = L.fillRadiance;
        engine.setLights(lights);
        pbr::Weather weather;
        weather.windSpeed = options.inspection ? 0.0f : L.windSpeed;
        math::vec3 wd = v3(L.windDirection);
        wd.y = 0.0f;
        weather.windDir = glm::length(wd) > 1.0e-4f ? glm::normalize(wd) : math::vec3(1.0f, 0.0f, 0.0f);
        roomWindVelocity = weather.windDir * weather.windSpeed;
        engine.setWeather(weather);
    };
    applyLight();

    const float startZ = options.inspection ? options.inspectionZ : -32.0f;
    const auto resetCamera = [&](math::vec3& p, float& yaw, float& pitch) {
        p = {fo::pathCenterX(startZ, fieldConfig), 0.0f, startZ};
        yaw = 0.05f;
        pitch = 0.02f;
    };
    math::vec3 position;
    float yaw, pitch;
    resetCamera(position, yaw, pitch);
    auto* window = ctx.window().glfw();
    std::array<bool, GLFW_KEY_LAST + 1> previousKeys{};
    auto pressed = [&](int key) {
        const bool down = glfwGetKey(window, key) == GLFW_PRESS;
        const bool edge = down && !previousKeys[key];
        previousKeys[key] = down;
        return edge;
    };
    double mouseX = 0, mouseY = 0;
    glfwGetCursorPos(window, &mouseX, &mouseY);

    const auto writeInspectionMetadata = [&](std::ostream& out) {
        out << ",\"directional_pair_lighting\":" << (options.referenceLighting ? "false" : "true")
            << ",\"directional_pair_ambient_strength\":" << config.directionalPairAmbientStrength
            << ",\"background_sky\":true,\"full_seed_heads\":" << (options.fullSeedHeads ? "true" : "false")
            << ",\"inspection\":" << (options.inspection ? "true" : "false") << ",\"hidden_slots\":[";
        for (std::size_t i = 0; i < options.hiddenSlots.size(); ++i) {
            if (i) out << ',';
            out << std::quoted(options.hiddenSlots[i]);
        }
        out << ']';
    };

    std::vector<double> frameSamples, gpuSamples, simSamples;
    std::vector<double> viewPreparationSamples, dynamicPreparationSamples;
    std::vector<double> collectionSamples, planSamples, graphCpuSamples;
    const bool measurePreparation = !options.report.empty();
    std::map<std::string, std::vector<double>> passSamples;
    struct CaptureSelection {
        math::vec3 eye, direction;
        double simTime;
        bool confirmed;
        std::uint32_t fieldSeed, ecologySeed, petals, pollinators, shelteredPollinators;
        fo::FlurryBackend backend;
        std::uint64_t generation, resetEpoch;
        double flurryTime;
        bool glow;
        std::string biome;
        float season;
        bool lod, gusts, flurrySuspended;
        float deformationPhaseSeconds;
        math::vec3 windVelocity;
    };
    std::map<std::uint64_t, CaptureSelection> captureSelections;
    bool capturePending = false, captured = false, autoCaptureRequested = false;
    bool glow = options.glow, paused = options.inspection;
    float seasonRate = options.seasonRate;
    float seasonAccum = 0.0f;
    std::uint64_t submitted = 0, presented = 0, lastGpuSerial = 0, measuredFrames = 0, simSteps = 0;
    std::uint64_t warmupSubmissionSerial = 0;
    std::uint32_t captureCount = 0;
    std::uint64_t flurryAcceptedSteps = 0, flurryRejectedSteps = 0;
    bool flurrySuspended = false;
    int attempts = 0;
    double elapsed = 0, measuredSeconds = 0, simTime = 0, accumulator = 0;
    constexpr double kStep = 1.0 / 60.0;
    auto previousTime = Clock::now();
    const auto runStart = previousTime;
    std::cout << "Controls: WASD walk, Shift run, right-drag look, F petals, B pollinators, G glow, T season step, Y season cycle, N biome, L LOD, P pause, R reset, Space capture, Esc quit.\n";

    while (!ctx.shouldClose() && (options.frames == 0 || attempts < options.frames)
           && (options.seconds == 0.0 || std::chrono::duration<double>(Clock::now() - runStart).count() < options.seconds)) {
        const auto start = Clock::now();
        const float dt = std::clamp(std::chrono::duration<float>(start - previousTime).count(), 0.0f, 0.1f);
        previousTime = start;
        elapsed += dt;
        ctx.pollEvents();
        if (pressed(GLFW_KEY_ESCAPE)) glfwSetWindowShouldClose(window, GLFW_TRUE);
        if (pressed(GLFW_KEY_R)) resetCamera(position, yaw, pitch);
        if (pressed(GLFW_KEY_G)) glow = !glow;
        if (pressed(GLFW_KEY_P) && !options.inspection) paused = !paused;
        if (pressed(GLFW_KEY_F)) {
            const auto requestedCount = petalCount == 0 ? 6000u : 0u;
            if (flurryProducer.reset(requestedCount, flurryConfig, raster, requestedFlurryBackend)) {
                petalCount = requestedCount;
                flurrySuspended = false;
            } else {
                std::cerr << "Flurry toggle rejected: " << flurryProducer.lastError() << '\n';
            }
        }
        if (pressed(GLFW_KEY_B)) {
            pollinatorCount = pollinatorCount == 0 ? 128u : 0u;
            pollinatorAttractors = fo::buildPollinatorAttractors(grid, surface, eco, biome, bridge.season(), float(simTime));
            dirtyPollinators();
            pollinators = fo::initializePollinators(pollinatorCount, grid, surface, eco, biome, bridge.season(), pollinatorConfig);
        }
        if (pressed(GLFW_KEY_T)) {
            float nextSeason = bridge.season() + 0.125f;
            if (nextSeason > 1.001f) nextSeason -= 1.0f;
            bridge.setSeason(nextSeason);
            pollinatorAttractors = fo::buildPollinatorAttractors(grid, surface, eco, biome, bridge.season(), float(simTime));
            std::cout << "Season -> " << bridge.season() << " (" << fo::seasonLabel(bridge.season())
                      << ") blooms shown=" << bridge.metrics().bloomsShown
                      << " hidden=" << bridge.metrics().bloomsHidden << '\n';
        }
        if (pressed(GLFW_KEY_Y)) {
            seasonRate = seasonRate > 0.0f ? 0.0f : 0.025f;
            std::cout << "Season auto-cycle -> " << (seasonRate > 0.0f ? "on (0.025/s)" : "off") << '\n';
        }
        if (pressed(GLFW_KEY_N)) {
            engine.waitIdle();
            biomeIndex = (biomeIndex + 1) % biomeCount;
            generateScene(biomeList[biomeIndex], -1.0f);
            flurrySuspended = false;
            applyLight();
        }
        if (pressed(GLFW_KEY_L)) {
            lodConfig.enabled = !lodConfig.enabled;
            bridge.setLodConfig(lodConfig);
        }
        double x, y;
        glfwGetCursorPos(window, &x, &y);
        if (!options.inspection && glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) {
            yaw -= static_cast<float>(x - mouseX) * 0.003f;
            pitch = std::clamp(pitch - static_cast<float>(y - mouseY) * 0.003f, -1.2f, 1.2f);
        }
        mouseX = x; mouseY = y;
        const math::vec3 forward(std::sin(yaw), 0, std::cos(yaw));
        const math::vec3 right(-forward.z, 0, forward.x);
        const float speed = glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ? 10.0f : 3.5f;
        math::vec3 movement(0);
        if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) movement += forward;
        if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) movement -= forward;
        if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) movement += right;
        if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) movement -= right;
        if (!options.inspection && glm::length(movement) > 0) position += glm::normalize(movement) * speed * dt;
        if (options.scripted) {
            position.z = startZ + 6.0f * float(elapsed) * 0.25f;
            position.x = fo::pathCenterX(position.z, fieldConfig);
            yaw = 0.25f * std::sin(float(elapsed) * 0.3f);
        }
        const float limit = fieldConfig.worldHalfExtent * 0.8f;
        position.x = std::clamp(position.x, -limit, limit);
        position.z = std::clamp(position.z, -limit, limit);
        position.y = surface.sample(position.x, position.z).height + 1.7f;
        const math::vec3 direction(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch));
        Camera camera{.eye = position, .target = position + direction, .fovYRad = math::radians(62.0f), .zfar = 280.0f};
        const auto viewPreparationStart = measurePreparation ? Clock::now() : Clock::time_point{};
        bridge.updateView({position.x, position.y, position.z});
        const double viewPreparationMs = measurePreparation ? milliseconds(viewPreparationStart) : 0.0;

        // Bounded environment/agent cadence; petal continuation uses its accepted publication time.
        const auto simStart = Clock::now();
        if (!paused) {
            if (seasonRate > 0.0f) {
                seasonAccum += dt;
                if (seasonAccum >= 1.0f / 15.0f) {
                    const float nextS = std::fmod(bridge.season() + seasonRate * seasonAccum, 1.0f);
                    bridge.setSeason(nextS < 0.0f ? nextS + 1.0f : nextS);
                    pollinatorAttractors = fo::buildPollinatorAttractors(grid, surface, eco, biome, bridge.season(), float(simTime));
                    seasonAccum = 0.0f;
                }
            }
            accumulator = std::min(accumulator + dt, 4.0 * kStep);
            while (accumulator >= kStep) {
                if (petalCount > 0 && !flurrySuspended) {
                    const auto receipt = flurryProducer.step(float(kStep), flurryProducer.delivered().simulationTime);
                    if (receipt.accepted) ++flurryAcceptedSteps;
                    else {
                        ++flurryRejectedSteps;
                        flurrySuspended = true;
                        std::cerr << "Flurry suspended; toggle F to reset: " << flurryProducer.lastError() << '\n';
                    }
                }
                if (!pollinators.empty()) {
                    dirtyPollinators();
                    fo::stepPollinatorsCpu(pollinators, float(kStep), float(simTime),
                                           grid, surface, eco, biome, pollinatorAttractors, pollinatorConfig);
                }
                simTime += kStep;
                accumulator -= kStep;
                ++simSteps;
            }
        }
        fo::GlowConfig glowConfig;
        glowConfig.intensity = glow ? 1.0f : 0.0f;
        // One selected phase drives CPU observation and every shader pass. The
        // host clock stops while paused; presentation/camera cadence may continue.
        const float observationPhase = static_cast<float>(simTime);
        const math::vec3 observationWind = roomWindVelocity;
        const DeformationFrameIntent deformationIntent{
            .phaseSeconds = observationPhase, .windVelocity = observationWind};
        const auto flurryObservation = flurryProducer.delivered();
        const auto dynamicPreparationStart = measurePreparation ? Clock::now() : Clock::time_point{};
        bridge.updateDynamic(observationPhase, glowConfig, flurryObservation.petals, 0.045f, pollinators,
            {.petalGeneration = flurryObservation.generation,
             .petalResetEpoch = flurryObservation.resetEpoch,
             .pollinatorRevision = pollinatorRevision});
        const double dynamicPreparationMs = measurePreparation ? milliseconds(dynamicPreparationStart) : 0.0;
        const double simMs = milliseconds(simStart);

        const bool autoCapture = !options.capture.empty() && !autoCaptureRequested
            && (options.captureSecond >= 0.0
                ? std::chrono::duration<double>(start - runStart).count() >= options.captureSecond
                : attempts >= options.warmup + 30);
        if (pressed(GLFW_KEY_SPACE) || autoCapture) {
            const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto output = autoCapture ? options.capture
                : std::filesystem::path("snapshots/forest-opus/frame-" + std::to_string(stamp) + "-"
                                        + std::to_string(++captureCount) + ".png");
            prepareParent(output);
            const auto admission = loop.requestCaptureOutcome([&, output](const vk::CaptureOutcome& result) {
                capturePending = false;
                if (result.status != vk::CaptureStatus::Completed) { captureSelections.clear(); return; }
                const auto selected = captureSelections.find(result.submissionSerial);
                if (selected == captureSelections.end()) throw std::runtime_error("Capture has no matching submitted observation");
                const auto& image = result.image;
                std::vector<std::uint8_t> rgba(image.pixels, image.pixels + std::size_t(image.width) * image.height * 4);
                if (image.format == VK_FORMAT_B8G8R8A8_SRGB || image.format == VK_FORMAT_B8G8R8A8_UNORM)
                    for (std::size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);
                std::ofstream png(output, std::ios::binary | std::ios::out | std::ios::noreplace);
                if (!png) throw std::runtime_error("Cannot create capture without overwriting");
                const auto writePng = [](void* context, void* data, int size) {
                    static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size);
                };
                if (!stbi_write_png_to_func(writePng, &png, int(image.width), int(image.height), 4,
                                            rgba.data(), int(image.width * 4)) || !png)
                    throw std::runtime_error("Failed writing capture");
                const auto& s = selected->second;
                std::ofstream meta(output.string() + ".json", std::ios::out | std::ios::noreplace);
                if (!meta) throw std::runtime_error("Cannot create capture metadata without overwriting");
                meta << std::setprecision(std::numeric_limits<double>::max_digits10)
                     << "{\"schema_version\":1,\"room\":\"forest-lichtung-02-opus\",\"submission_serial\":" << result.submissionSerial
                     << ",\"presentation_confirmed\":" << (s.confirmed ? "true" : "false")
                     << ",\"eye\":[" << s.eye.x << ',' << s.eye.y << ',' << s.eye.z << ']'
                     << ",\"direction\":[" << s.direction.x << ',' << s.direction.y << ',' << s.direction.z << ']'
                     << ",\"sim_time\":" << s.simTime
                     << ",\"deformation_phase_seconds\":" << s.deformationPhaseSeconds
                     << ",\"wind_velocity\":[" << s.windVelocity.x << ',' << s.windVelocity.y << ',' << s.windVelocity.z << ']'
                     << ",\"field_seed\":" << s.fieldSeed
                     << ",\"ecology_seed\":" << s.ecologySeed << ",\"petals\":" << s.petals
                     << ",\"pollinators\":" << s.pollinators
                     << ",\"sheltered_pollinators\":" << s.shelteredPollinators
                     << ",\"flurry_backend\":\"" << fo::flurryBackendName(s.backend)
                     << "\",\"flurry_generation\":" << s.generation
                     << ",\"flurry_reset_epoch\":" << s.resetEpoch
                     << ",\"flurry_time\":" << s.flurryTime
                     << ",\"flurry_suspended\":" << (s.flurrySuspended ? "true" : "false")
                     << ",\"glow\":" << (s.glow ? "true" : "false") << ",\"biome\":\"" << s.biome
                     << "\",\"season\":" << s.season << ",\"lod\":" << (s.lod ? "true" : "false")
                     << ",\"gusts\":" << (s.gusts ? "true" : "false")
                     << ",\"quality\":\"" << options.quality << "\",\"exposure\":" << exposure << ",\"width\":" << image.width
                     << ",\"height\":" << image.height;
                writeInspectionMetadata(meta);
                meta << "}\n";
                captureSelections.clear();
                captured = true;
                std::cout << "Captured " << output << " submission " << result.submissionSerial << '\n';
            });
            if (admission == vk::CaptureAdmission::Accepted) capturePending = true;
            if (autoCapture && admission == vk::CaptureAdmission::Accepted) autoCaptureRequested = true;
        }

        const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
            if (!bridge.draw(engine, draw)) throw std::runtime_error("Forest Opus draw admission failed");
            char text[360];
            std::snprintf(text, sizeof(text),
                "FOREST LICHTUNG 02 OPUS [%s | %.2f %s%s] | %u inst (near %u far %u thin %u) | ~%lluk tri | %u poll (%u lee) | %u petals (%s) | glow %s | LOD %s%s | WASD/Shift/RMB/F/B/G/T/Y/N/L/P/Space",
                biome.name.c_str(), bridge.season(), fo::seasonLabel(bridge.season()), seasonRate > 0.0f ? " ~" : "",
                bridge.metrics().staticInstances, bridge.metrics().nearInstances, bridge.metrics().farInstances, bridge.metrics().thinnedInstances,
                static_cast<unsigned long long>(bridge.metrics().submittedTriangles / 1000u),
                bridge.metrics().pollinators, bridge.metrics().shelteredPollinators,
                bridge.metrics().petals, fo::flurryBackendName(flurryProducer.activeBackend()),
                glow ? "on" : "off", lodConfig.enabled ? "on" : "off",
                flurrySuspended ? " | PETALS SUSPENDED" : paused ? " | PAUSED" : "");
            draw.drawText(text, {18, 22}, 16.0f);
        }, {}, deformationIntent);
        ++attempts;
        if (attempts <= options.warmup) warmupSubmissionSerial = loop.lastSubmittedSerial();
        if (vk::frameOutcomeSubmitted(outcome)) ++submitted;
        if (capturePending && vk::frameOutcomeSubmitted(outcome))
            captureSelections.emplace(loop.lastSubmittedSerial(),
                CaptureSelection{position, direction, simTime, vk::frameOutcomePresentationConfirmed(outcome),
                    fieldConfig.seed, ecologyConfig.seed, petalCount, bridge.metrics().pollinators,
                    bridge.metrics().shelteredPollinators, flurryProducer.activeBackend(),
                    flurryProducer.delivered().generation, flurryProducer.delivered().resetEpoch,
                    flurryProducer.delivered().simulationTime, glow, biome.name, bridge.season(),
                    lodConfig.enabled, biome.light.windGusts, flurrySuspended,
                    observationPhase, observationWind});
        if (vk::frameOutcomePresentationConfirmed(outcome)) ++presented;
        if (vk::frameOutcomeRequiresHostRecovery(outcome)) throw std::runtime_error("Native presentation requires recovery; restart room");
        const double frameMs = milliseconds(start);
        const auto& timing = engine.lastRenderGpuTelemetry();
        if (attempts > options.warmup && vk::frameOutcomeSubmitted(outcome)) {
            ++measuredFrames;
            appendSample(frameSamples, frameMs);
            appendSample(simSamples, simMs);
            if (measurePreparation) {
                appendSample(viewPreparationSamples, viewPreparationMs);
                appendSample(dynamicPreparationSamples, dynamicPreparationMs);
            }
            measuredSeconds += frameMs / 1000.0;
        }
        // A completed sample belongs to an earlier submission, including when
        // the current attempt skipped. Exclude the actual warmup serial range.
        if (timing.sampled && timing.submissionSerial > lastGpuSerial) {
            lastGpuSerial = timing.submissionSerial;
            if (attempts > options.warmup && timing.submissionSerial > warmupSubmissionSerial) {
                appendSample(gpuSamples, timing.graphMilliseconds);
                if (measurePreparation && timing.cpuTiming.sampled) {
                    appendSample(collectionSamples, timing.cpuTiming.drawCollectionMilliseconds);
                    appendSample(planSamples, timing.cpuTiming.renderPlanMilliseconds);
                    appendSample(graphCpuSamples, timing.cpuTiming.graphRecordMilliseconds);
                }
                for (const auto& pass : timing.passes) appendSample(passSamples[pass.name], pass.milliseconds);
            }
        }
        if (attempts % 120 == 0) {
            std::cout << "frame " << attempts << ": CPU " << frameMs << " ms, sim+glow " << simMs
                      << " ms, GPU " << timing.graphMilliseconds << " ms\n";
            glfwSetWindowTitle(window, ("Forest Lichtung 02 Opus | GPU " + std::to_string(timing.graphMilliseconds).substr(0, 4)
                                        + " ms | WASD / RMB / F / B / G / T / Y / N / L / Space").c_str());
        }
    }
    engine.waitIdle();
    if (loop.finishCaptures() != VK_SUCCESS) throw std::runtime_error("Capture retirement failed");
    if (!options.report.empty()) {
        prepareParent(options.report);
        std::ofstream report(options.report, std::ios::out | std::ios::noreplace);
        if (!report) throw std::runtime_error("Cannot open report");
        report << std::setprecision(8) << "{\n\"schema_version\":1,\"room\":\"forest-lichtung-02-opus\",\"attempts\":" << attempts
               << ",\"submitted\":" << submitted << ",\"presented\":" << presented
               << ",\"width\":" << swap.extent().width << ",\"height\":" << swap.extent().height
               << ",\"present_mode\":" << int(swap.presentMode()) << ",\"quality\":\"" << options.quality
               << "\",\"biome\":\"" << biome.name << "\",\"season\":" << bridge.season()
               << ",\"lod_enabled\":" << (lodConfig.enabled ? "true" : "false")
               << ",\"wind_gusts\":" << (biome.light.windGusts ? "true" : "false")
               << ",\"exposure\":" << exposure << ",\"warmup\":" << options.warmup
               << ",\"fps\":" << (measuredSeconds > 0 ? double(measuredFrames) / measuredSeconds : 0)
               << ",\"generation_ms\":" << generationMs << ",\"sim_steps\":" << simSteps
               << ",\"petals\":" << petalCount
               << ",\"pollinators\":" << bridge.metrics().pollinators
               << ",\"sheltered_pollinators\":" << bridge.metrics().shelteredPollinators
               << ",\"flurry_backend\":\"" << fo::flurryBackendName(flurryProducer.activeBackend())
               << "\",\"flurry_generation\":" << flurryProducer.delivered().generation
               << ",\"flurry_reset_epoch\":" << flurryProducer.delivered().resetEpoch
               << ",\"flurry_time\":" << flurryProducer.delivered().simulationTime
               << ",\"flurry_accepted_steps\":" << flurryAcceptedSteps
               << ",\"flurry_rejected_steps\":" << flurryRejectedSteps
               << ",\"flurry_suspended\":" << (flurrySuspended ? "true" : "false")
               << ",\"drawn_slots\":" << bridge.metrics().drawnSlots
               << ",\"drawn_triangles\":" << bridge.metrics().drawnTriangles
               << ",\"static_instances\":" << bridge.metrics().staticInstances
               << ",\"near_instances\":" << bridge.metrics().nearInstances
               << ",\"far_instances\":" << bridge.metrics().farInstances
               << ",\"thinned_instances\":" << bridge.metrics().thinnedInstances
               << ",\"lod_rebins\":" << bridge.metrics().lodRebins
               << ",\"lod_spatial_groups\":" << bridge.metrics().lodSpatialGroups
               << ",\"lod_eligible_records\":" << bridge.metrics().lodEligibleRecords
               << ",\"lod_selection_updates\":" << bridge.metrics().lodSelectionUpdates
               << ",\"lod_record_classifications\":" << bridge.metrics().lodRecordClassifications
               << ",\"lod_record_reuses\":" << bridge.metrics().lodRecordReuses
               << ",\"lod_group_reuses\":" << bridge.metrics().lodGroupReuses
               << ",\"selection_packets\":" << bridge.metrics().selectionPackets
               << ",\"selection_count_record_visits\":" << bridge.metrics().selectionCountRecordVisits
               << ",\"selection_count_record_reuses\":" << bridge.metrics().selectionCountRecordReuses
               << ",\"selection_count_packet_reuses\":" << bridge.metrics().selectionCountPacketReuses
               << ",\"appearance_refreshes\":" << bridge.metrics().appearanceRefreshes
               << ",\"dynamic_observation_reuses\":" << bridge.metrics().dynamicObservationReuses
               << ",\"static_packing_reuses\":" << bridge.metrics().staticPackingReuses
               << ",\"packing_index_references\":" << bridge.metrics().packingIndexReferences
               << ",\"packing_record_visits\":" << bridge.metrics().packingRecordVisits
               << ",\"indexed_packing_assemblies\":" << bridge.metrics().indexedPackingAssemblies
               << ",\"static_slot_payload_reuses\":" << bridge.metrics().staticSlotPayloadReuses
               << ",\"static_instance_payload_reuses\":" << bridge.metrics().staticInstancePayloadReuses
               << ",\"static_payload_instances_prepared\":" << bridge.metrics().staticPayloadInstancesPrepared
               << ",\"static_instance_comparison_skips\":" << bridge.metrics().staticInstanceComparisonSkips
               << ",\"bloom_selection_reuses\":" << bridge.metrics().bloomSelectionReuses
               << ",\"static_capacity_bytes_per_slot\":" << bridge.metrics().staticCapacityBytesPerSlot
               << ",\"dynamic_capacity_bytes_per_slot\":" << bridge.metrics().dynamicCapacityBytesPerSlot
               << ",\"blooms_shown\":" << bridge.metrics().bloomsShown
               << ",\"blooms_hidden\":" << bridge.metrics().bloomsHidden
               << ",\"glowing_blooms\":" << bridge.metrics().glowingBlooms << ",\"draw_slots\":" << bridge.metrics().slots
               << ",\"submitted_triangles\":" << bridge.metrics().submittedTriangles
               << ",\"all_near_triangles\":" << bridge.metrics().allNearTriangles
               << ",\"dynamic_upload_bytes\":" << bridge.metrics().dynamicUploadBytesPerFrame
               << ",\"captured\":" << (captured ? "true" : "false") << ",\"metrics\":{";
        bool comma = false;
        auto metric = [&](const std::string& name, const std::vector<double>& v) {
            if (comma) report << ',';
            comma = true;
            report << '\n' << '"' << name << "\":{\"samples\":" << v.size()
                   << ",\"p50_ms\":";
            if (v.empty()) {
                report << "null,\"p95_ms\":null,\"p99_ms\":null}";
            } else {
                report << percentile(v, 0.5) << ",\"p95_ms\":" << percentile(v, 0.95)
                       << ",\"p99_ms\":" << percentile(v, 0.99) << '}';
            }
        };
        metric("cpu_frame", frameSamples); metric("cpu_sim_glow", simSamples); metric("gpu_graph", gpuSamples);
        metric("cpu_forest_view_preparation", viewPreparationSamples);
        metric("cpu_forest_dynamic_preparation", dynamicPreparationSamples);
        metric("cpu_draw_collection", collectionSamples);
        metric("cpu_render_plan", planSamples);
        metric("cpu_graph_record", graphCpuSamples);
        report << "},\"passes\":{"; comma = false;
        for (const auto& [name, values] : passSamples) metric(name, values);
        report << "}";
        report << ",\"slot_workloads\":[";
        for (std::size_t i = 0; i < bridge.slots().size(); ++i) {
            const auto& slot = bridge.slots()[i];
            if (i) report << ',';
            report << "{\"name\":" << std::quoted(slot.name)
                   << ",\"visible\":" << (slot.visible ? "true" : "false")
                   << ",\"instances\":" << slot.count
                   << ",\"triangles_per_instance\":" << slot.host.triangleCount() << '}';
        }
        report << ']';
        writeInspectionMetadata(report);
        report << "}\n";
    }
    std::cout << "Presented " << presented << '/' << attempts << "; frame p50 " << percentile(frameSamples, 0.5)
              << " ms, GPU p50 " << percentile(gpuSamples, 0.5) << " ms\n";
    if (!options.capture.empty() && !captured) throw std::runtime_error("Requested capture did not complete");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "[forest-opus] " << e.what() << '\n';
    return 1;
}
