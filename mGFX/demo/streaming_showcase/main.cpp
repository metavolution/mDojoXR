// demo/streaming_showcase/main.cpp — Seamless Asynchronous Asset Streaming
//
// ─── PURPOSE ──────────────────────────────────────────────────────────────
// One CPU worker loads and fits each asset. The render thread polls the prepared
// result and adopts it; the engine's uploader owns GPU transfers. Adoption may
// still perform work on the render thread.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <future>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "PreparedChunk.h"
#include "NearestPreparation.h"
#include "NearestReplay.h"
#include "ReplayBounds.h"
#include "ReplayPublication.h"
#include "StreamingOptions.h"
#include "StreamingTimeline.h"
#include "mgfx/Engine.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/SceneReplayItemCount.h"
#include "mgfx/scene/UniversalAssetLoader.h"
#include "mgfx/scene/gltf/GLTFLoader.h"
#if MGFX_HAS_USD
#  include "mgfx/scene/usd/USDLoader.h"
#endif

using namespace mgfx;
using streaming_showcase::PreparedChunk;

namespace {

enum class StreamState { Waiting, Pending, Loaded, Dormant, Released, Failed };

const char* streamStateName(StreamState state) noexcept {
    switch (state) {
        case StreamState::Waiting: return "Waiting";
        case StreamState::Pending: return "Pending";
        case StreamState::Loaded: return "Loaded";
        case StreamState::Dormant: return "Dormant (resident)";
        case StreamState::Released: return "Released to engine";
        case StreamState::Failed: return "Failed";
    }
    return "Unknown";
}

struct StreamedChunk {
    std::string path;
    std::string label;
    math::vec3 position;

    // Async state
    std::future<std::unique_ptr<PreparedChunk>> futurePrepared;
    std::shared_ptr<streaming_showcase::PreparationProgress> progress =
        std::make_shared<streaming_showcase::PreparationProgress>();
    std::chrono::steady_clock::time_point preparationStarted{};
    double preparationWaitMs = 0.0;
    std::string failureReason;
    // The main thread owns lifecycle state; worker phase is observational only.
    StreamState state = StreamState::Waiting;
    
    scene::SceneHandle handle;
    scene::SceneReplayCost replayCost{};
    math::mat4 fit = math::mat4(1.0f);
    std::optional<streaming_showcase::ReplayBounds> replayBounds;

    StreamedChunk(std::string p, std::string l, math::vec3 pos) : path(std::move(p)), label(std::move(l)), position(pos) {}
    StreamedChunk(StreamedChunk&&) = default;
    StreamedChunk& operator=(StreamedChunk&&) = default;
};

// Progress is observational; the future alone hands off the CPU result. Catch
// preparation exceptions here, leaving native adoption exceptions to propagate.
std::unique_ptr<PreparedChunk> takeReadyPreparation(StreamedChunk& chunk) {
    if (chunk.state != StreamState::Pending) return nullptr;
    if (!chunk.futurePrepared.valid())
        throw std::logic_error("pending chunk has no preparation future");
    if (chunk.futurePrepared.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return nullptr;

    chunk.preparationWaitMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - chunk.preparationStarted).count();
    const auto fail = [&chunk](std::string reason) {
        chunk.failureReason = std::move(reason);
        chunk.state = StreamState::Failed;
        std::fprintf(stderr, "Failed to stream chunk %.64s: %.256s\n",
                     chunk.label.c_str(), chunk.failureReason.c_str());
    };
    std::unique_ptr<PreparedChunk> prepared;
    try {
        prepared = chunk.futurePrepared.get();
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& error) {
        const char* message = error.what();
        fail(*message ? message : "CPU preparation failed");
        return nullptr;
    }
    if (!prepared) {
        fail("preparation returned no result");
        return nullptr;
    }
    if (!prepared->outcome.success || !prepared->fit) {
        fail(streaming_showcase::preparationFailureMessage(*prepared));
        return nullptr;
    }
    return prepared;
}

struct ChunkSpec {
    std::string_view path;
    std::string_view label;
    math::vec3 position;
};

void drawHandle(Drawable& d, const scene::SceneHandle& h, const math::mat4& fit) {
    scene::drawSceneHandle(d, h, fit);
}

// Call outside frame recording. False retains the handle for a later retry;
// Engine owns submission safety; the sample owns only its lifecycle state.
void releaseDormantChunks(std::span<StreamedChunk> chunks, Engine& engine) {
    for (auto& chunk : chunks) {
        if (chunk.state == StreamState::Dormant && engine.tryRetireScene(chunk.handle))
            chunk.state = StreamState::Released;
    }
}

// Select CPU preparation intent only; a chunk remains Waiting until dispatch succeeds.
std::optional<std::size_t> findNextPreparationChunk(
    std::span<const StreamedChunk> chunks, const math::vec3& eye, bool nearest,
    std::span<streaming_showcase::NearestPreparationCandidate> scratch,
    double maxDistanceSquared = std::numeric_limits<double>::infinity(),
    double lookaheadSeconds = 0.0, const math::vec3& velocity = {}) {
    if (!nearest) {
        for (std::size_t i = 0; i < chunks.size(); ++i)
            if (chunks[i].state == StreamState::Waiting) return i;
        return std::nullopt;
    }
    if (scratch.size() < chunks.size())
        throw std::invalid_argument("nearest preparation candidate storage is too small");
    const auto prediction = streaming_showcase::predictPreparationEye(
        {double(eye.x), double(eye.y), double(eye.z)},
        {double(velocity.x), double(velocity.y), double(velocity.z)}, lookaheadSeconds);
    if (!prediction)
        throw std::invalid_argument(streaming_showcase::nearestPreparationFailureMessage(prediction.error()));
    const auto& preparationEye = *prediction;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        const auto& chunk = chunks[i];
        const bool waiting = chunk.state == StreamState::Waiting;
        double distanceSquared = 0.0;
        if (waiting) {
            const double dx = double(chunk.position.x) - preparationEye[0];
            const double dy = double(chunk.position.y) - preparationEye[1];
            const double dz = double(chunk.position.z) - preparationEye[2];
            distanceSquared = dx * dx + dy * dy + dz * dz;
        }
        scratch[i] = {distanceSquared, waiting};
    }
    const auto selection = streaming_showcase::selectNearestPreparation(
        scratch.first(chunks.size()), maxDistanceSquared);
    if (!selection)
        throw std::invalid_argument(streaming_showcase::nearestPreparationFailureMessage(selection.error()));
    return *selection;
}

// Selection changes application replay intent only. Resident handles stay owned
// by their chunks, so a later camera position can reactivate a dormant chunk.
// Optional cached bounds describe fitted, undeformed CPU geometry. This is
// replay policy, not a frustum/occlusion certificate or a retirement decision.
scene::SceneReplayCost selectNearestChunks(
    std::span<StreamedChunk> chunks, const math::vec3& eye,
    const scene::SceneReplayCost& limits, std::size_t capacity,
    std::span<streaming_showcase::NearestReplayCandidate> candidates,
    std::span<std::size_t> selected, unsigned hysteresisPercent = 0,
    double maxDistanceSquared = std::numeric_limits<double>::infinity(),
    bool useReplayBounds = false) {
    if (candidates.size() < chunks.size())
        throw std::invalid_argument("nearest replay candidate storage is too small");
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        const auto& chunk = chunks[i];
        const bool resident = chunk.state == StreamState::Loaded || chunk.state == StreamState::Dormant;
        double distanceSquared = 0.0;
        if (resident) {
            if (useReplayBounds) {
                if (!chunk.replayBounds)
                    throw std::invalid_argument("resident chunk has no measured replay bounds");
                const auto distance = streaming_showcase::squaredDistanceToReplayBounds(
                    *chunk.replayBounds, {double(eye.x), double(eye.y), double(eye.z)});
                if (!distance)
                    throw std::invalid_argument("invalid resident replay bounds or camera position");
                distanceSquared = *distance;
            } else {
                const double dx = double(chunk.position.x) - double(eye.x);
                const double dy = double(chunk.position.y) - double(eye.y);
                const double dz = double(chunk.position.z) - double(eye.z);
                distanceSquared = dx * dx + dy * dy + dz * dz;
            }
        }
        candidates[i] = {chunk.replayCost, distanceSquared, resident,
                         chunk.state == StreamState::Loaded};
    }
    const auto plan = streaming_showcase::planNearestReplay(
        candidates.first(chunks.size()), limits, capacity, selected, hysteresisPercent, maxDistanceSquared);
    if (!plan) throw std::invalid_argument(streaming_showcase::nearestReplayFailureMessage(plan.error()));

    // Validate/plan before publication. These state assignments cannot throw
    // and neither move nor release the immutable scene handles.
    for (auto& chunk : chunks)
        if (chunk.state == StreamState::Loaded || chunk.state == StreamState::Dormant)
            chunk.state = StreamState::Dormant;
    for (std::size_t i = 0; i < plan->selectedCount; ++i)
        chunks[selected[i]].state = StreamState::Loaded;
    return plan->total;
}

}  // namespace

int main(int argc, char** argv) try {
    RenderQuality quality = RenderQuality::high();
    const auto qualityParse = quality.parseFromArgvDetailed(argc, argv);
    if (!qualityParse.success) {
        std::fprintf(stderr, "Render quality: %s\n", qualityParse.diagnostic.message.c_str());
        return 2;
    }

    const std::array chunkSpecs{
        ChunkSpec{"sabers/obiwan_lightsaber_solo.glb", "Obi-Wan Saber", {-3.0f, 0.0f, 0.0f}},
        ChunkSpec{"sabers/luke_skywalkers_lightsaber.glb", "Luke Saber", {0.0f, 0.0f, 0.0f}},
        ChunkSpec{"enemy-drones/drone1.glb", "Enemy Drone", {3.0f, 0.0f, 0.0f}},
        ChunkSpec{"rooms/room01-complete.glb", "Room", {0.0f, 0.0f, 6.0f}},
    };
    const auto options = streaming_showcase::parseStreamingOptions(argc, argv, chunkSpecs.size());
    if (!options) {
        std::fprintf(stderr, "Streaming options: %s\n", options.error());
        return 2;
    }
    const auto replayWindowCapacity = options->replayWindowCapacity;
    const auto nearestReplayCapacity = options->nearestReplayCapacity;
    const auto nearestReplayHysteresisPercent = options->nearestReplayHysteresisPercent;
    const auto nearestReplayRadiusSquared = options->nearestReplayRadiusSquared;
    const auto nearestReplayRadius = std::sqrt(nearestReplayRadiusSquared);
    const auto nearestPreparationRadiusSquared = options->nearestPreparationRadiusSquared;
    const auto nearestPreparationRadius = std::sqrt(nearestPreparationRadiusSquared);
    const auto preparationLookaheadSeconds = options->preparationLookaheadSeconds;
    const bool releaseDormant = options->releaseDormant;
    const bool prepareNearest = options->prepareNearest;
    const bool replayBoundsEnabled = options->replayBounds;

    std::string assetDir = "assets/gfx-assets/";
#ifdef MGFX_DEMO_ASSET_DIR
    assetDir = std::string(MGFX_DEMO_ASSET_DIR);
#endif

    Engine::Config cfg{};
    cfg.quality = quality;
    cfg.validateShaderContract = true;
    cfg.maxMaterials = 256;
    if (cfg.maxInstancesPerFrame > std::numeric_limits<std::size_t>::max() / sizeof(scene::InstanceData))
        throw std::overflow_error("streaming replay instance-byte limit overflow");
    const scene::SceneReplayCost replayLimits{
        cfg.maxDrawItemsPerFrame,
        static_cast<std::size_t>(cfg.maxInstancesPerFrame) * sizeof(scene::InstanceData)};
    // Loaded scenes remain immutable and replay once; HUD text uses TextPass.
    scene::SceneReplayCost admittedReplayCost{};
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 18.0f;
#endif

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX Streaming Showcase",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine engine(ctx, swap, loop, cfg);

    // These chunks load once; retaining CPU scene copies in the LRU adds no reuse.
    scene::UniversalAssetLoader loader(scene::UniversalAssetLoader::Config{.cacheCapacity = 0});
    loader.registerFormatLoader(std::make_unique<scene::gltf::GLTFLoader>());
#if MGFX_HAS_USD
    loader.registerFormatLoader(std::make_unique<scene::usd::USDLoader>());
#endif

    // Define chunks to be streamed in as the camera moves.
    std::vector<StreamedChunk> chunks;
    chunks.reserve(chunkSpecs.size());
    for (const auto& spec : chunkSpecs)
        chunks.emplace_back(assetDir + std::string(spec.path), std::string(spec.label), spec.position);

    // Reuse cold publication scratch; ordinary drawing never rebuilds the plan.
    std::vector<scene::SceneReplayCost> activeReplayCosts;
    std::vector<std::size_t> activeReplayIndices;
    if (replayWindowCapacity != 0) {
        activeReplayCosts.reserve(chunks.size());
        activeReplayIndices.reserve(chunks.size());
    }
    std::vector<streaming_showcase::NearestReplayCandidate> nearestCandidates;
    std::vector<std::size_t> nearestSelection;
    if (nearestReplayCapacity != 0) {
        nearestCandidates.resize(chunks.size());
        nearestSelection.resize(chunks.size());
    }
    std::vector<streaming_showcase::NearestPreparationCandidate> preparationCandidates;
    if (prepareNearest) preparationCandidates.resize(chunks.size());

    // Destruction joins accepted work before futures and the borrowed loader
    // are destroyed, including when the window closes or an exception escapes.
    core::TaskGraph streamWorker(1);

    pbr::Atmosphere atmo{};
    atmo.horizonTint   = math::vec3(0.42f, 0.36f, 0.32f);
    atmo.zenithTint    = math::vec3(0.20f, 0.13f, 0.10f);
    atmo.worldRadiance = 0.55f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind                = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = math::vec3(-0.40f, -1.00f, -0.35f);
    reg.slots[0].color               = math::vec3(1.00f, 0.96f, 0.88f);
    reg.slots[0].radiance            = 3.4f;
    reg.slots[0].castsShadow         = true;
    reg.activeCount = 1;
    engine.setLights(reg);

    Camera cam{
        .eye      = math::vec3(0.0f, 0.30f, 6.5f),
        .target   = math::vec3(0.0f, 0.10f, 0.0f),
        .fovYRad  = math::radians(46.0f),
    };

    streaming_showcase::StreamingTimeline timeline(streaming_showcase::StreamingTimeline::Clock::now());

    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        const auto frameTime = streaming_showcase::StreamingTimeline::Clock::now();
        const double t = timeline.elapsedSeconds(frameTime);
        const double th = t * 0.2;
        const math::vec3 currentEye(static_cast<float>(std::sin(th) * 8.0), 2.0f,
                                    static_cast<float>(std::cos(th) * 8.0));
        
        // One pending request covers queued, running and ready-but-unconsumed
        // preparation, so completed CPU scenes cannot accumulate behind rendering.
        if (timeline.dispatchDue(frameTime) &&
            std::none_of(chunks.begin(), chunks.end(), [](const auto& chunk) {
                return chunk.state == StreamState::Pending;
            })) {
            // The sample owns this orbit and its analytical velocity. Only CPU
            // preparation uses a tangent lead; replay stays on the actual eye.
            const math::vec3 preparationVelocity{
                0.2f * currentEye.z, 0.0f, -0.2f * currentEye.x};
            const auto selectedWaiting = findNextPreparationChunk(
                chunks, currentEye, prepareNearest, preparationCandidates, nearestPreparationRadiusSquared,
                preparationLookaheadSeconds, preparationVelocity);
            if (selectedWaiting) {
                auto& chunk = chunks[*selectedWaiting];
                const auto preparationStarted = std::chrono::steady_clock::now();
                auto future = streamWorker.enqueue([&loader, path = chunk.path, label = chunk.label,
                                                    position = chunk.position, progress = chunk.progress,
                                                    replayBoundsEnabled]() {
                    return streaming_showcase::prepareChunk(
                        loader, path, label, position, progress.get(), replayBoundsEnabled);
                });
                chunk.preparationStarted = preparationStarted;
                chunk.futurePrepared = std::move(future);
                chunk.state = StreamState::Pending;
                timeline.didDispatch(preparationStarted);
            }
        }

        // Check for completed streams
        for (auto& chunk : chunks) {
            auto prepared = takeReadyPreparation(chunk);
            if (!prepared) continue;
            const auto fit = *prepared->fit;
            if (replayBoundsEnabled && !prepared->replayBounds)
                throw std::logic_error("prepared chunk has no measured replay bounds");
            prepared->sources.dismiss();
            auto handle = engine.adopt(prepared->outcome.scene);
            const auto replayCost = scene::estimateSceneReplayCost(handle);
            if (replayWindowCapacity != 0) {
                activeReplayCosts.clear();
                activeReplayIndices.clear();
                // Requests are serialized and dispatched in inventory order,
                // so this is also oldest-first successful publication order.
                for (std::size_t i = 0; i < chunks.size(); ++i) {
                    if (chunks[i].state == StreamState::Loaded) {
                        activeReplayCosts.push_back(chunks[i].replayCost);
                        activeReplayIndices.push_back(i);
                    }
                }
            }
            const auto publication = streaming_showcase::planReplayPublication(
                admittedReplayCost, replayCost, replayLimits, activeReplayCosts,
                replayWindowCapacity, nearestReplayCapacity);
            if (!publication) {
                chunk.failureReason = publication.error();
                chunk.state = StreamState::Failed;
                std::fprintf(stderr, "Failed to admit streamed chunk %s: %s\n",
                             chunk.label.c_str(), chunk.failureReason.c_str());
                continue;
            }
            chunk.fit = fit;
            chunk.replayBounds = prepared->replayBounds;
            chunk.handle = std::move(handle);
            chunk.replayCost = replayCost;
            // Only a fully installed candidate changes replay selection.
            // Dormant chunks retain ownership until optional retirement
            // below is accepted by the engine.
            for (std::size_t i = 0; i < publication->dropCount; ++i)
                chunks[activeReplayIndices[i]].state = StreamState::Dormant;
            admittedReplayCost = publication->total;
            // Publish the terminal state only after adoption and its handle succeed.
            chunk.state = nearestReplayCapacity != 0 ? StreamState::Dormant : StreamState::Loaded;
            std::printf("Streamed chunk adopted successfully: %s\n", chunk.label.c_str());
        }

        if (releaseDormant) releaseDormantChunks(chunks, engine);

        // Camera orbit
        cam.eye = currentEye;
        cam.target = math::vec3(0.0f, 0.0f, 0.0f);

        if (nearestReplayCapacity != 0)
            admittedReplayCost = selectNearestChunks(
                chunks, cam.eye, replayLimits, nearestReplayCapacity, nearestCandidates, nearestSelection,
                nearestReplayHysteresisPercent, nearestReplayRadiusSquared, replayBoundsEnabled);

        engine.runFrame(cam, [&](Drawable& d) {
            std::size_t waiting = 0, pending = 0, loaded = 0, dormant = 0, released = 0, failed = 0;
            for (const auto& chunk : chunks) {
                switch (chunk.state) {
                    case StreamState::Waiting: ++waiting; break;
                    case StreamState::Pending: ++pending; break;
                    case StreamState::Loaded:
                        ++loaded;
                        drawHandle(d, chunk.handle, chunk.fit);
                        break;
                    case StreamState::Dormant: ++dormant; break;
                    case StreamState::Released: ++released; break;
                    case StreamState::Failed: ++failed; break;
                }
            }
            d.drawText("Asynchronous Streaming Showcase", math::vec2(16.0f, 14.0f), 16.0f);
            char nearestMode[96]{};
            if (nearestReplayCapacity != 0) {
                if (std::isfinite(nearestReplayRadius))
                    std::snprintf(nearestMode, sizeof(nearestMode), "nearest%s (%u%% hysteresis, radius %.3g)",
                                  replayBoundsEnabled ? " bounds" : "", nearestReplayHysteresisPercent, nearestReplayRadius);
                else
                    std::snprintf(nearestMode, sizeof(nearestMode), "nearest%s (%u%% hysteresis)",
                                  replayBoundsEnabled ? " bounds" : "", nearestReplayHysteresisPercent);
            }
            char summary[384]{};
            char preparationMode[80]{};
            if (prepareNearest) {
                if (preparationLookaheadSeconds > 0.0 && std::isfinite(nearestPreparationRadius))
                    std::snprintf(preparationMode, sizeof(preparationMode), "nearest origins (radius %.3g, lead %.3gs)",
                                  nearestPreparationRadius, preparationLookaheadSeconds);
                else if (preparationLookaheadSeconds > 0.0)
                    std::snprintf(preparationMode, sizeof(preparationMode), "nearest origins (unbounded, lead %.3gs)",
                                  preparationLookaheadSeconds);
                else if (std::isfinite(nearestPreparationRadius))
                    std::snprintf(preparationMode, sizeof(preparationMode), "nearest origins (radius %.3g)",
                                  nearestPreparationRadius);
                else
                    std::snprintf(preparationMode, sizeof(preparationMode), "nearest origins (unbounded)");
            }
            std::snprintf(summary, sizeof(summary),
                          "Prep %s  |  Replay %s  |  Waiting %zu  |  Pending %zu  |  Loaded %zu  |  Dormant %zu (resident)  |  Released %zu  |  Failed %zu  |  Replay budget %zu/%zu items, %zu/%zu instance bytes",
                          prepareNearest ? preparationMode : "inventory",
                          nearestReplayCapacity != 0 ? nearestMode : (replayWindowCapacity != 0 ? "rolling" : "append"),
                          waiting, pending, loaded, dormant, released, failed,
                          admittedReplayCost.queueItems, replayLimits.queueItems,
                          admittedReplayCost.dynamicInstanceBytes, replayLimits.dynamicInstanceBytes);
            d.drawText(std::string_view(summary), math::vec2(16.0f, 38.0f), 16.0f);

            const auto now = std::chrono::steady_clock::now();
            const auto rows = std::min<std::size_t>(chunks.size(), 4U);
            for (std::size_t index = 0; index < rows; ++index) {
                const auto& chunk = chunks[index];
                const char* status = streamStateName(chunk.state);
                if (chunk.state == StreamState::Pending) {
                    status = streaming_showcase::preparationPhaseName(
                        chunk.progress->phase.load(std::memory_order_relaxed));
                }
                char row[512]{};
                if (chunk.state == StreamState::Waiting) {
                    std::snprintf(row, sizeof(row), "%.64s: %s", chunk.label.c_str(), status);
                } else if (chunk.state == StreamState::Loaded) {
                    std::snprintf(row, sizeof(row),
                                  "%.64s: %s  |  prep + wait %.1f ms  |  replay <= %zu items, %zu instance bytes/frame",
                                  chunk.label.c_str(), status, chunk.preparationWaitMs,
                                  chunk.replayCost.queueItems,
                                  chunk.replayCost.dynamicInstanceBytes);
                } else {
                    const double elapsed = chunk.state == StreamState::Pending
                        ? std::chrono::duration<double, std::milli>(now - chunk.preparationStarted).count()
                        : chunk.preparationWaitMs;
                    std::snprintf(row, sizeof(row), "%.64s: %s  |  prep + wait %.1f ms%s%.256s",
                                  chunk.label.c_str(), status, elapsed,
                                  chunk.state == StreamState::Failed ? "  |  " : "",
                                  chunk.state == StreamState::Failed ? chunk.failureReason.c_str() : "");
                }
                d.drawText(std::string_view(row),
                           math::vec2(16.0f, 62.0f + static_cast<float>(index) * 22.0f), 16.0f);
            }
        });
    }
    
    engine.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "fatal: %s\n", e.what());
    return 1;
}
