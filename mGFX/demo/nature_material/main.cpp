// Optional recipe -> GPU bake -> owned material bindings -> ordinary draw.
// Keep generation outside the frame callback; the renderer owns no rebuild policy.
//
// All four spheres start from one synchronous setup batch. The fourth is a
// LIVE procedural material: its texture recipe changes at the
// host-selected cadence. Only changed desired recipes are requested; the initial
// recipe is already cold-baked. Wear mode stops new requests after saturation.
// MaterialBaker skips unchanged requests and regenerates without a queue stall
// (one bake in flight, latest request wins, active material stays drawable).
// Rejected live submissions reporting Vulkan OOM retry at most once per second;
// harvesting and drawing continue during the host-owned cooldown.
// The default and looping showcases animate roughness through the cheap scalar
// path. Wet modes, eased/smoother sequences, one-shot morph and distance modes hold the cold scalar so their
// authored endpoints stay fixed.
//
//   --seconds N   exit after N seconds      --static   disable live regeneration/motion
//   --bake-hz N   texture recipe cadence in Hz (default 15, maximum 240)
//   --submit-hz N cap GPU bake submissions per second (default unlimited)
//   --bake-extent N  texture extent 512 or 1024 (default 512)
//   --bake-budget-mib N  positive payload budget in MiB (default 64)
//     Budget covers four startup outputs and one scratch payload, not total VRAM;
//     extent 1024 requires an explicitly larger budget, such as 128 MiB.
//   --wear        roll the live sphere; travel grows quantized procedural wear
//   --transition  cycle between authored recipes in bounded parameter steps
//   --sequence    bark -> stone -> hold -> weathered -> bark
//   --eased-sequence  eased transitions and holds with a weathered cut
//   --smoother-sequence  smootherstep transitions and holds with a weathered cut
//   --wet-cycle  dry -> wet -> hold -> dry
//   --cycle-seconds N  full loop period for the above modes (default 20 seconds)
//   --reverse-sequence  traverse the loop backwards
//   --pingpong-sequence  traverse out and back within one full loop period
//     Playback flags are mutually exclusive and require one of the four looping modes.
//   --wet-response  respond to an 8-second wet pulse, then dry
//   --wet-response-curved  absorb/saturate/dry at authored wetness-dependent rates
//   --wet-band U,W,D  repeat up to 8 times to author upper wetness and wetting/drying half-lives in seconds
//     Selects curved response; bounds must increase to 1 and half-lives must be positive and finite.
//     Curved response options take precedence within the wet-response mode family.
//   --distance-sequence N  roll N metres from bark to weathered, then hold
//   --pingpong-distance N  reverse the distance sequence every N metres
//   --morph-seconds N  smoothly morph once to the weathered recipe, then hold
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>

#include "DemoOptions.h"
#include "mgfx/Engine.h"
#include "mgfx/nature/ProceduralMaterialBake.h"
#include "mgfx/vk/Common.h"

namespace {
constexpr double kWearSpeedMetersPerSecond = 0.5;
constexpr double kBakeRetrySeconds = 1.0;
constexpr float kSphereRadius = 0.8f;
struct MaterialOwner {
    mgfx::MaterialLibrary* library = nullptr;
    mgfx::MaterialHandle handle = mgfx::kInvalidMaterial;
    ~MaterialOwner() {
        if (library && handle != mgfx::kInvalidMaterial) library->releaseMaterial(handle);
    }
    MaterialOwner() = default;
    MaterialOwner(const MaterialOwner&) = delete;
    MaterialOwner& operator=(const MaterialOwner&) = delete;
};
}

int main(int argc, char** argv) try {
    using namespace mgfx;
    // Validate the CPU configuration before creating any native owner.
    const auto options = material_authoring::parseDemoOptions(argc, argv);
    const auto live = options.live;
    const auto seconds = options.seconds;
    const auto bakeHz = options.bakeHz;
    const auto submitHz = options.submitHz;
    const auto& bakeOptions = options.bake;
    const auto& samplerOptions = options.sampler;
    const auto wear = samplerOptions.wear;
    const auto distanceSequenceMeters = samplerOptions.distanceSequenceMeters;
    const auto pingPongDistanceMeters = samplerOptions.pingPongDistanceMeters;
    const nature::MaterialWearProfile wearProfile{};
    const auto framePolicy = samplerOptions.framePolicy(live);
    vk::Context::CreateInfo contextInfo{};
    contextInfo.width = 1280;
    contextInfo.height = 720;
    contextInfo.title = "mGFX - procedural material baking";
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    vk::Context context(contextInfo);
    vk::Swapchain swapchain(context);
    vk::FrameLoop loop(context, swapchain);
    Engine::Config config{};
    config.quality = RenderQuality::standard();
    config.quality.bloomEnabled = false;
    config.quality.shadowsEnabled = false;
    config.quality.shadowAtlasEnabled = false;
    config.quality.textOverlayEnabled = false;
    config.maxCullingDrawsPerFrame = 0;
    config.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    Engine engine(context, swapchain, loop, config);
    auto sphere = vk::Mesh::makeSphere(context, kSphereRadius, 64, 32);
    std::array<MaterialOwner, 4> materials;
    constexpr std::array families{nature::MaterialFamily::Sand,
                                  nature::MaterialFamily::Rock,
                                  nature::MaterialFamily::BrickWall,
                                  nature::MaterialFamily::Bark};
    static_assert(families.size() == material_authoring::BakeOptions::kStartupMaterialCount);
    std::array<nature::SurfaceMaterialRecipe, families.size()> recipes{};
    for (std::size_t i = 0; i < materials.size(); ++i) {
        recipes[i].family = families[i];
        recipes[i].seed = 42u + static_cast<std::uint32_t>(i);
    }
    const auto liveRecipe = recipes.back();
    // One scratch buffer/program and one retired submission prepare all four.
    // Images are linear RGBA8, including the mean-preserving normal mip chain.
    auto initialImages = nature::bakeMaterials(context, recipes, bakeOptions.extent, bakeOptions.maxPayloadBytes);
    std::shared_ptr<const nature::SurfaceMaterialImages> initialLiveImages;
    for (std::size_t i = 0; i < materials.size(); ++i) {
        auto images = std::move(initialImages[i]);
        pbr::Material material{};
        material.roughness = 1.0f; // The baked MRAO supplies roughness, multiplied by this factor.
        materials[i].library = engine.materials();
        materials[i].handle = materials[i].library->createUniqueMaterial(material);
        // Binding owners are retained by desired state and frozen frame slots.
        // The normal binding explicitly tags Rgba8Mean; do not retag direction maps.
        materials[i].library->updateMaterialImageBindings(
            materials[i].handle, nature::materialBindings(*images));
        if (live && i == 3) initialLiveImages = std::move(images);
    }
    // Static mode needs only the already-published cold bakes.
    std::optional<nature::MaterialBaker> baker;
    if (live) {
        baker.emplace(context, nature::MaterialBaker::Config{
            .extent = bakeOptions.extent, .maxPayloadBytes = bakeOptions.maxPayloadBytes});
    }
    auto desiredRecipe = liveRecipe;
    // Pool retention is not permission to overwrite: binding owners must retire first.
    if (baker) baker->recycle(std::move(initialLiveImages));
    double lastRecipeTime = -1.0;
    double lastSubmissionTime = -1.0;
    double nextBakeAttemptTime = 0.0;
    std::optional<material_authoring::PreparedSampler> sampler;
    if (live) {
        sampler.emplace(liveRecipe, wearProfile, samplerOptions);
    }

    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = math::vec3(-0.4f, -1.0f, -0.3f);
    lights.slots[0].color = math::vec3(1.0f, 0.95f, 0.85f);
    lights.slots[0].radiance = 3.0f;
    engine.setLights(lights);
    const Camera camera{.eye = math::vec3(0.0f, 1.3f, 7.5f),
                        .target = math::vec3(0.0f),
                        .fovYRad = math::radians(45.0f)};
    const auto start = std::chrono::steady_clock::now();
    const auto submissionTime = [&start] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    double lastReport = -1.0;
    std::uint64_t published = 0;
    const auto publishGeneration = [&](std::optional<nature::MaterialBaker::Generation> generation) {
        if (!generation) return;
        engine.materials()->updateMaterialImageBindings(
            materials[3].handle, nature::materialBindings(*generation->images));
        baker->recycle(std::move(generation->images));
        ++published;
    };
    try {
        while (!context.shouldClose()) {
            context.pollEvents();
            const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (seconds > 0.0 && t >= seconds) break;
            const double bakeTime = std::floor(t * bakeHz) / bakeHz;
            // This example's host owns motion and its cumulative path length.
            // Reversals change signed displacement, never accumulated wear.
            const double pathPhase = framePolicy.moveSphere
                ? std::fmod(t * kWearSpeedMetersPerSecond, 2.0) : 0.0;
            const float pathZ = static_cast<float>(pathPhase <= 1.0 ? pathPhase : 2.0 - pathPhase);
            if (live) {
                // Request once per sample; a fully worn texture needs no new recipe.
                if (bakeTime != lastRecipeTime && (!wear || desiredRecipe.corrosion < 1.0f)) {
                    const auto recipe = sampler->sample(
                        bakeTime, bakeTime * kWearSpeedMetersPerSecond);
                    // The initial desired recipe was already cold-baked and
                    // published; later equal samples also need no new request.
                    if (recipe != desiredRecipe) {
                        baker->requestIfChanged(recipe);
                        desiredRecipe = recipe;
                    }
                    lastRecipeTime = bakeTime;
                }
                // Harvest outside recovery: fence/publication failures stay fatal,
                // and a completed generation is published before another attempt.
                publishGeneration(baker->poll(nature::MaterialBaker::SubmissionPolicy::Defer));
                const bool allowSubmit = t >= nextBakeAttemptTime &&
                    (submitHz == 0.0 || lastSubmissionTime < 0.0 ||
                     (t - lastSubmissionTime) * submitHz >= 1.0);
                if (allowSubmit) {
                    const auto before = baker->status();
                    if (before.inFlightRevision == 0 &&
                        before.requestedRevision != before.completedRevision) {
                        std::optional<nature::MaterialBaker::Generation> generation;
                        try {
                            // The harvest left no flight: this call cannot query a
                            // fence, so a typed OOM here belongs to a new attempt.
                            generation = baker->poll(nature::MaterialBaker::SubmissionPolicy::Allow);
                        } catch (const vk::VulkanError& error) {
                            if (error.result() != VK_ERROR_OUT_OF_HOST_MEMORY &&
                                error.result() != VK_ERROR_OUT_OF_DEVICE_MEMORY) throw;
                            nextBakeAttemptTime = submissionTime() + kBakeRetrySeconds;
                            std::fprintf(stderr,
                                "[mgfx nature_material demo] %s; new bakes deferred for %.1f s\n",
                                error.what(), kBakeRetrySeconds);
                        }
                        if (submitHz > 0.0 && baker->status().submittedBakes != before.submittedBakes)
                            lastSubmissionTime = submissionTime();
                        publishGeneration(std::move(generation));
                    }
                }
                // Authored fixed-scalar modes retain the cold roughness.
                if (framePolicy.animateRoughness) {
                    pbr::Material scalar{};
                    scalar.roughness = static_cast<float>(0.55 + 0.45 * std::sin(t * 1.3));
                    engine.materials()->updateMaterial(materials[3].handle, scalar);
                }
            }
            engine.runFrame(camera, [&](Drawable& draw) {
                for (std::size_t i = 0; i < materials.size(); ++i) {
                    auto model = glm::translate(math::mat4(1.0f),
                        math::vec3((float(i) - 1.5f) * 2.0f, 0.0f, i == 3 ? pathZ : 0.0f));
                    if (framePolicy.moveSphere && i == 3)
                        model = glm::rotate(model, pathZ / kSphereRadius, math::vec3(1.0f, 0.0f, 0.0f));
                    draw.draw(sphere, materials[i].handle, model);
                }
            });
            if (live && t - lastReport >= 1.0) {
                lastReport = t;
                const auto s = baker->status();
                if (wear)
                    std::printf("distance %.2f m (%.2f m to full wear, %u steps); ",
                                t * kWearSpeedMetersPerSecond, wearProfile.metersToFullWear,
                                wearProfile.steps);
                else if (distanceSequenceMeters > 0.0)
                    std::printf("distance %.2f m (%.2f m to final material); ",
                                t * kWearSpeedMetersPerSecond, distanceSequenceMeters);
                else if (pingPongDistanceMeters > 0.0)
                    std::printf("distance %.2f m (%.2f m per leg); ",
                                t * kWearSpeedMetersPerSecond, pingPongDistanceMeters);
                std::printf("t=%5.1fs bake cadence %.6g Hz, requested %llu, bakes %llu submitted / %llu completed, "
                            "%llu unchanged, %llu coalesced, %llu recycled, %llu published, petrify=%.2f acid=%.2f, last latency %.2f ms\n",
                            t, bakeHz, static_cast<unsigned long long>(s.requestedRevision),
                            static_cast<unsigned long long>(s.submittedBakes),
                            static_cast<unsigned long long>(s.completedBakes),
                            static_cast<unsigned long long>(s.unchangedRequests),
                            static_cast<unsigned long long>(s.coalescedRequests),
                            static_cast<unsigned long long>(s.recycledImageTriplets),
                            static_cast<unsigned long long>(published),
                            desiredRecipe.petrify, desiredRecipe.corrosion, s.lastLatencySeconds * 1e3);
            }
        }
    } catch (...) {
        // Retire accepted draws before borrowed mesh storage leaves this scope.
        engine.waitIdle();
        throw;
    }
    engine.waitIdle();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "[mgfx nature_material demo] %s\n", error.what());
    return 1;
}
