#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "app/QuestSplashFramePump.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"
#include "mgfx/vk/XRFrameReceipt.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void require(bool cond, const char* label) {
    ++gChecks;
    if (!cond) {
        ++gFailures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

bool payloadsBitIdentical(
    const std::shared_ptr<const mgfx::scene::TexturePayload>& a,
    const std::shared_ptr<const mgfx::scene::TexturePayload>& b) {
    if (!a && !b) return true;
    if (!a || !b) return false;
    if (a->format() != b->format() ||
        a->role() != b->role() ||
        a->width() != b->width() ||
        a->height() != b->height() ||
        a->contentSha256() != b->contentSha256()) {
        return false;
    }
    const auto aBytes = a->bytes();
    const auto bBytes = b->bytes();
    if (aBytes.size() != bBytes.size()) return false;
    for (std::size_t i = 0; i < aBytes.size(); ++i) {
        if (aBytes[i] != bBytes[i]) return false;
    }
    const auto aMips = a->mips();
    const auto bMips = b->mips();
    if (aMips.size() != bMips.size()) return false;
    for (std::size_t i = 0; i < aMips.size(); ++i) {
        if (aMips[i].level != bMips[i].level ||
            aMips[i].width != bMips[i].width ||
            aMips[i].height != bMips[i].height ||
            aMips[i].offset != bMips[i].offset ||
            aMips[i].size != bMips[i].size) {
            return false;
        }
    }
    return true;
}

bool bakedSetsBitIdentical(
    const mgfx::procedural2B::surfaces::BakedTextureSet& a,
    const mgfx::procedural2B::surfaces::BakedTextureSet& b) {
    return payloadsBitIdentical(a.baseColor, b.baseColor) &&
           payloadsBitIdentical(a.normal, b.normal) &&
           payloadsBitIdentical(a.metallicRoughnessAo, b.metallicRoughnessAo);
}

void testConcurrentBatchBakeBitExactAndMultiMaterial() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::surfaces;

    const SeedTree rootSeed(0xC3D3CAFEu);

    patterns::HoneycombVoronoiParams kumikoParams{};
    kumikoParams.mode = patterns::CellularPatternMode::KumikoAsanoha;
    kumikoParams.hexRadius = 0.24f;
    kumikoParams.ribHalfWidth = 0.015f;
    const auto kumiko = patterns::generateHoneycombVoronoi(kumikoParams, rootSeed.child("kumiko"));

    patterns::ReactionDiffusionParams rdParams{};
    rdParams.preset = patterns::GrayScottPreset::Coral;
    rdParams.width = 64u;
    rdParams.height = 64u;
    rdParams.steps = 90u;
    const auto rd = patterns::solveReactionDiffusion(rdParams, rootSeed.child("rd"), nullptr);

    const std::array<TextureBakeCompression, 3> compressions = {
        TextureBakeCompression::UncompressedRgba8,
        TextureBakeCompression::MobileAstc4x4Eac,
        TextureBakeCompression::DesktopBc7Bc5,
    };

    mgfx::core::TaskGraph workers(4);

    for (const auto compression : compressions) {
        TextureBakeParams timberParams{};
        timberParams.width = 128u;
        timberParams.height = 128u;
        timberParams.bakeNormalAndOrm = true;
        timberParams.retainEmissiveInBaseColorAlpha = true;
        timberParams.compression = compression;

        TextureBakeParams stoneParams{};
        stoneParams.width = 64u;
        stoneParams.height = 64u;
        stoneParams.bakeNormalAndOrm = true;
        stoneParams.compression = compression;

        TextureBakeParams kumikoBakeParams{};
        kumikoBakeParams.width = 128u;
        kumikoBakeParams.height = 64u;
        kumikoBakeParams.bakeNormalAndOrm = false;
        kumikoBakeParams.compression = compression;

        TextureBakeParams barkParams{};
        barkParams.width = 64u;
        barkParams.height = 128u;
        barkParams.bakeNormalAndOrm = true;
        barkParams.compression = compression;

        std::vector<PatternTextureBakeRequest> requests;
        requests.push_back(PatternTextureBakeRequest{
            .evaluator = makeTimberWithInlayEvaluator(
                {0.62f, 0.42f, 0.24f}, {0.18f, 0.11f, 0.06f}, {0.10f, 0.85f, 0.95f},
                rootSeed.child("timber")),
            .params = timberParams,
        });
        requests.push_back(PatternTextureBakeRequest{
            .evaluator = makeStonePatinaEvaluator(
                {0.28f, 0.24f, 0.19f}, {0.20f, 0.44f, 0.18f},
                rootSeed.child("stone"), &rd),
            .params = stoneParams,
        });
        requests.push_back(PatternTextureBakeRequest{
            .evaluator = makeKumikoScreenEvaluator(
                kumiko, {0.15f, 0.09f, 0.05f}, {0.95f, 0.85f, 0.60f}, 0.55f),
            .params = kumikoBakeParams,
        });
        requests.push_back(PatternTextureBakeRequest{
            .evaluator = makeBotanicalSurfaceEvaluator(
                {0.32f, 0.22f, 0.14f}, {0.13f, 0.08f, 0.05f},
                rootSeed.child("bark"), true),
            .params = barkParams,
        });

        std::vector<BakedTextureSet> sequential;
        sequential.reserve(requests.size());
        for (const auto& req : requests) {
            sequential.push_back(bakeProceduralTextureSet(req.evaluator, req.params, nullptr));
        }

        const auto batchedA = bakePatternTextureSetBatch(requests, &workers);
        const auto batchedB = bakePatternTextureSetBatch(requests, &workers);

        require(batchedA.size() == requests.size(), "batch output count matches request count");
        require(batchedB.size() == requests.size(), "second batch output count matches request count");
        for (std::size_t i = 0; i < requests.size(); ++i) {
            require(bakedSetsBitIdentical(sequential[i], batchedA[i]),
                    "concurrent batch output is bit-identical to sequential bake");
            require(bakedSetsBitIdentical(batchedA[i], batchedB[i]),
                    "concurrent batch output is deterministic across runs");
        }
        require(!bakedSetsBitIdentical(batchedA[0], batchedA[1]),
                "distinct requests produce distinct material payloads");
    }

    require(bakePatternTextureSetBatch({}, &workers).empty(), "empty batch returns empty vector");
}

void testBoundedSurfaceBakeCacheWithBatch() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::surfaces;

    const SeedTree seed(9911u);
    mgfx::core::TaskGraph workers(2);
    SurfaceBakeCache cache(2ull * 1024ull * 1024ull, 16u);

    TextureBakeParams params{};
    params.width = 64u;
    params.height = 64u;
    params.bakeNormalAndOrm = true;
    params.compression = TextureBakeCompression::UncompressedRgba8;

    std::vector<PatternTextureBakeRequest> requests;
    std::vector<std::vector<std::uint8_t>> keys;
    for (int i = 0; i < 3; ++i) {
        SurfaceBakeKeyBuilder builder;
        builder.text("cache-batch-item");
        builder.u32(static_cast<std::uint32_t>(i));
        auto key = std::move(builder).finish();
        require(key.has_value(), "cache key builds");
        keys.push_back(*key);
        requests.push_back(PatternTextureBakeRequest{
            .evaluator = makeBotanicalSurfaceEvaluator(
                {0.2f + 0.1f * i, 0.3f, 0.15f}, {0.1f, 0.08f, 0.06f},
                seed.child("m" + std::to_string(i)), true),
            .params = params,
        });
    }

    const auto baked = bakePatternTextureSetBatch(requests, &workers);
    for (std::size_t i = 0; i < requests.size(); ++i) {
        cache.insert(keys[i], baked[i]);
    }
    require(cache.entryCount() == 3u, "all 3 small materials fit within bounded cache");
    require(cache.retainedBytes() <= cache.capacityBytes(), "retained bytes bounded by capacity");
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const auto hit = cache.find(keys[i]);
        require(hit.has_value() && bakedSetsBitIdentical(*hit, baked[i]),
                "cache lookup returns exact batched payload");
    }
}

void testSplashPumpPumpsWhilePending() {
    std::atomic<bool> workDone{false};
    int lifecyclePolls = 0;
    int splashFrames = 0;

    const auto outcome = mdojo::runQuestSplashFramePump(
        [&workDone]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(45));
            workDone.store(true, std::memory_order_release);
            return 42;
        },
        [&lifecyclePolls]() {
            ++lifecyclePolls;
            return true;
        },
        [&splashFrames]() {
            ++splashFrames;
            mgfx::vk::XRFrameReceipt receipt{};
            receipt.disposition = mgfx::vk::XRFrameDisposition::Presented;
            receipt.frameBegun = true;
            return receipt;
        },
        std::chrono::milliseconds(5));

    require(outcome.completed, "splash pump completes once async CPU work returns");
    require(!outcome.stoppedByLifecycle, "completed run is not marked stoppedByLifecycle");
    require(!outcome.hasXRFailure(), "healthy splash pump reports no XR failure");
    require(outcome.value.has_value() && *outcome.value == 42,
            "splash pump preserves CPU task return value");
    require(workDone.load(std::memory_order_acquire), "async CPU work ran to completion");
    require(splashFrames >= 2 && outcome.splashFramesPumped == static_cast<std::uint64_t>(splashFrames),
            "splash pump drives multiple splash frames while async CPU work is pending");
    require(lifecyclePolls >= splashFrames, "lifecycle polled at least once per splash iteration");
}

void testSplashPumpStopsImmediatelyOnLifecycleStop() {
    int lifecyclePolls = 0;
    int splashFrames = 0;
    std::atomic<bool> observedStopFlag{false};

    const auto outcome = mdojo::runQuestSplashFramePump(
        [&observedStopFlag](const std::atomic<bool>& stopRequested) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            while (std::chrono::steady_clock::now() < deadline) {
                if (stopRequested.load(std::memory_order_acquire)) {
                    observedStopFlag.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        },
        [&lifecyclePolls]() {
            ++lifecyclePolls;
            return lifecyclePolls < 3;
        },
        [&splashFrames]() {
            ++splashFrames;
            return mgfx::vk::XRFrameReceipt{};
        },
        std::chrono::milliseconds(5));

    require(outcome.stoppedByLifecycle, "lifecycle false stops splash pump immediately");
    require(!outcome.completed, "lifecycle stop leaves completed == false");
    require(splashFrames == 2 && outcome.splashFramesPumped == 2u,
            "no splash frames pumped after pollLifecycle returns false");
    require(observedStopFlag.load(std::memory_order_acquire),
            "async worker observes stop request and exits promptly");
}

void testSplashPumpPropagatesCpuException() {
    bool caught = false;
    try {
        (void)mdojo::runQuestSplashFramePump(
            []() -> int {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                throw std::runtime_error("cpu room compilation failure");
            },
            []() { return true; },
            []() { return mgfx::vk::XRFrameReceipt{}; },
            std::chrono::milliseconds(3));
    } catch (const std::runtime_error& err) {
        caught = (std::string(err.what()) == "cpu room compilation failure");
    }
    require(caught, "splash pump propagates async CPU exceptions cleanly");
}

void testSplashPumpLatchesFatalXrFailure() {
    int splashCalls = 0;
    const auto outcome = mdojo::runQuestSplashFramePump(
        []() {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        },
        []() { return true; },
        [&splashCalls]() {
            ++splashCalls;
            mgfx::vk::XRFrameReceipt receipt{};
            receipt.disposition = mgfx::vk::XRFrameDisposition::Failed;
            receipt.failureStage = mgfx::vk::XRFrameStage::WaitFrame;
            receipt.nativeResult = -13;
            return receipt;
        },
        std::chrono::milliseconds(5));

    require(outcome.completed, "CPU work still finishes cleanly when XR splash frame fails");
    require(outcome.hasXRFailure(), "fatal XR splash failure is latched");
    require(outcome.xrFailure.has_value() &&
                outcome.xrFailure->failureStage == mgfx::vk::XRFrameStage::WaitFrame &&
                outcome.xrFailure->nativeResult == -13,
            "latched XR receipt retains exact failure stage and native result");
    require(splashCalls == 1 && outcome.splashFramesPumped == 1u,
            "splash pump stops calling XR after latching fatal XR failure");
}

}  // namespace

int main() {
    testConcurrentBatchBakeBitExactAndMultiMaterial();
    testBoundedSurfaceBakeCacheWithBatch();
    testSplashPumpPumpsWhilePending();
    testSplashPumpStopsImmediatelyOnLifecycleStop();
    testSplashPumpPropagatesCpuException();
    testSplashPumpLatchesFatalXrFailure();

    std::cout << "Concurrent bake & splash pump contract: " << gChecks
              << " checks, " << gFailures << " failures\n";
    return gFailures == 0 ? 0 : 1;
}
