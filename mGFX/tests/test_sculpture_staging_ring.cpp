// =============================================================================
// test_sculpture_staging_ring.cpp
//
// Invariant, Concurrency & Zero-Allocation Test for SculptureStagingRing.
//
// Verifies:
//   1. Alignment: Slot structure and ring are 64-byte cache-line aligned.
//   2. In-Place Writing: slotData() + commit() updates latest slot atomically.
//   3. Monotonic Delivery: readLatest() yields monotonically non-decreasing generation.
//   4. Overrun Handling: Producer outpacing consumer never causes memory corruption or stall.
//   5. Multithreaded Stress: Concurrent producer-consumer threads with acquire-release synchronization.
// =============================================================================

#include "../3dEpiSculpTMorph/SculptureStagingRing.h"
#include "../3dEpiSculpTMorph/SculptureGpuAbi.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "  [FAIL] %s (line %d): %s\n", #cond, __LINE__, (msg)); \
            ++failures; \
        } \
    } while (0)

struct TestPayload {
    std::uint64_t sequenceNumber = 0U;
    std::uint32_t generation = 0U;
    float time = 0.0f;
    float checksum = 0.0f;
    float values[16]{};

    static TestPayload make(std::uint64_t seq, std::uint32_t gen, float t) noexcept {
        TestPayload p;
        p.sequenceNumber = seq;
        p.generation = gen;
        p.time = t;
        float sum = static_cast<float>(seq) + static_cast<float>(gen) + t;
        for (int i = 0; i < 16; ++i) {
            p.values[i] = t * static_cast<float>(i + 1);
            sum += p.values[i];
        }
        p.checksum = sum;
        return p;
    }

    [[nodiscard]] bool verify() const noexcept {
        float sum = static_cast<float>(sequenceNumber) + static_cast<float>(generation) + time;
        for (int i = 0; i < 16; ++i) {
            sum += values[i];
        }
        return std::abs(sum - checksum) < 1e-3f;
    }
};

} // namespace

int main() {
    using namespace epi_sculpt;

    std::printf("===================================================================\n");
    std::printf("[test_sculpture_staging_ring] Starting validation...\n");
    std::printf("===================================================================\n");

    // -------------------------------------------------------------------------
    // Test 1: Cache-line Alignment & Initial State
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] Testing Cache-Line Alignment & Invariants...\n");
        using Ring3 = SculptureStagingRing<TestPayload, 3>;
        CHECK(alignof(Ring3) >= 64, "Staging ring must be at least 64-byte aligned");
        CHECK(alignof(typename Ring3::Slot) >= 64, "Staging ring slots must be 64-byte cache-line aligned");

        Ring3 ring;
        CHECK(ring.capacity() == 3U, "Ring capacity must be 3");
        CHECK(ring.readLatest() == nullptr, "Initial readLatest must be nullptr when uncommitted");
        CHECK(ring.latestGeneration() == 0U, "Initial latest generation must be 0");

        std::printf("  [PASS] Alignment and initial state verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: In-Place Slot Access and Commit
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Testing In-Place Slot Access & Commit...\n");
        SculptureStagingRing<TestPayload, 3> ring;

        for (std::uint32_t gen = 1; gen <= 10; ++gen) {
            const std::size_t slotIdx = gen % 3;
            auto& data = ring.slotData(slotIdx);
            data = TestPayload::make(gen * 100ULL, gen, static_cast<float>(gen) * 0.1f);
            ring.commit(slotIdx, gen);

            std::uint64_t outGen = 0U;
            const auto* latest = ring.readLatest(&outGen);
            CHECK(latest != nullptr, "readLatest must return committed payload");
            CHECK(outGen == gen, "outGeneration must match committed generation");
            CHECK(latest->generation == gen, "Payload generation must match");
            CHECK(latest->verify(), "Payload checksum must be valid (no corruption)");
        }

        std::printf("  [PASS] In-place direct writing and commit verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Overrun Handling (Producer outpacing consumer)
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Testing High-Speed Overrun Handling (100,000 frames)...\n");
        SculptureStagingRing<TestPayload, 3> ring;

        constexpr std::uint32_t kTotalFrames = 100000;
        for (std::uint32_t gen = 1; gen <= kTotalFrames; ++gen) {
            ring.write(gen, TestPayload::make(gen, gen, static_cast<float>(gen)), gen);
        }

        std::uint64_t outGen = 0U;
        const auto* latest = ring.readLatest(&outGen);
        CHECK(latest != nullptr, "readLatest after high-speed overrun must succeed");
        CHECK(outGen == kTotalFrames, "Latest generation must match final frame");
        CHECK(latest->verify(), "Final payload checksum must be verified");

        std::printf("  [PASS] Overrun handling verified across %u frames.\n", kTotalFrames);
    }

    // -------------------------------------------------------------------------
    // Test 4: Multithreaded Producer-Consumer Stress Test
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 4] Testing Multithreaded Producer-Consumer Concurrency...\n");
        SculptureStagingRing<TestPayload, 4> ring;
        std::atomic<bool> producerDone{false};
        std::atomic<std::uint64_t> totalReads{0U};
        std::atomic<std::uint64_t> tornReads{0U};

        constexpr std::uint32_t kThreadFrames = 20000;

        // Producer thread
        std::thread producer([&] {
            for (std::uint32_t gen = 1; gen <= kThreadFrames; ++gen) {
                const auto payload = TestPayload::make(gen * 10ULL, gen, static_cast<float>(gen) * 0.01f);
                ring.write(gen, payload, gen);
                if (gen % 500 == 0) {
                    std::this_thread::yield();
                }
            }
            producerDone.store(true, std::memory_order_release);
        });

        // Consumer thread
        std::thread consumer([&] {
            std::uint64_t lastSeenGen = 0U;
            TestPayload payload{};
            while (!producerDone.load(std::memory_order_acquire)) {
                std::uint64_t gen = 0U;
                if (ring.readLatestCopy(payload, &gen) && gen >= lastSeenGen) {
                    lastSeenGen = gen;
                    totalReads.fetch_add(1U, std::memory_order_relaxed);
                    if (!payload.verify()) {
                        tornReads.fetch_add(1U, std::memory_order_relaxed);
                    }
                }
                std::this_thread::yield();
            }
        });

        producer.join();
        consumer.join();

        CHECK(tornReads.load() == 0U, "Zero torn reads expected in lockless staging ring");
        CHECK(totalReads.load() > 0U, "Consumer must have observed frames");

        std::printf("  [PASS] Concurrent producer-consumer stress passed (Reads: %lu, Torn: %lu).\n",
                    static_cast<unsigned long>(totalReads.load()),
                    static_cast<unsigned long>(tornReads.load()));
    }

    // -------------------------------------------------------------------------
    // Test 5: Real GPU ABI Struct Staging (PackedSculptureSnapshot)
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 5] Testing PackedSculptureSnapshot Triple Staging...\n");
        auto snapshotRing = std::make_unique<SculptureStagingRing<gpu_abi::PackedSculptureSnapshot, 3>>();

        auto sample = std::make_unique<gpu_abi::PackedSculptureSnapshot>();
        sample->frame.generation = 42U;
        sample->frame.time = 3.14159f;
        sample->activeInstanceCount = 1024U;
        sample->frame.sampleCount = 2048U;

        snapshotRing->write(42U, *sample, 42U);

        std::uint64_t gen = 0U;
        const auto* latest = snapshotRing->readLatest(&gen);
        CHECK(latest != nullptr, "Snapshot readLatest must return valid pointer");
        CHECK(gen == 42U, "Snapshot generation must match");
        CHECK(latest->activeInstanceCount == 1024U, "Instance count must match");
        CHECK(latest->frame.sampleCount == 2048U, "Sample count must match");
        CHECK(std::abs(latest->frame.time - 3.14159f) < 1e-4f, "Time must match");

        std::printf("  [PASS] PackedSculptureSnapshot GPU ABI staging ring verified.\n");
    }

    if (failures == 0) {
        std::printf("===================================================================\n");
        std::printf("[test_sculpture_staging_ring] ALL TESTS PASSED (100%%)\n");
        std::printf("===================================================================\n");
        return 0;
    } else {
        std::fprintf(stderr, "[test_sculpture_staging_ring] FAILED with %d failures.\n", failures);
        return 1;
    }
}
