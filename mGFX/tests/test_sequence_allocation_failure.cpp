#include "../../3dEpiSculpTMorph/SculptureSequenceRecorder.h"

#include <array>
#include <atomic>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <new>
#include <string>

namespace {
thread_local std::size_t failAllocationOfSize = 0;
thread_local bool allocationFailed = false;
thread_local bool failNextWorkerAllocation = false;
std::atomic<bool> workerAllocationFailed{false};
std::mutex sinkMutex;
std::condition_variable sinkCondition;
bool blockSink = false;
bool sinkEntered = false;
bool releaseSink = false;
}

// Caller-side faults target one size; the test sink arms the worker-side fault
// immediately before its first metadata-vector insertion.
void* operator new(std::size_t size) {
    if (failNextWorkerAllocation) {
        failNextWorkerAllocation = false;
        workerAllocationFailed.store(true, std::memory_order_relaxed);
        throw std::bad_alloc();
    }
    if (size != 0 && size == failAllocationOfSize) {
        failAllocationOfSize = 0;
        allocationFailed = true;
        throw std::bad_alloc();
    }
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

extern "C" int stbi_write_png(const char*, int width, int, int, const void*, int) {
    std::unique_lock lock(sinkMutex);
    if (blockSink) {
        sinkEntered = true;
        sinkCondition.notify_all();
        sinkCondition.wait(lock, [] { return releaseSink; });
    }
    if (width == 2) failNextWorkerAllocation = true;
    return 1;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    epi_sculpt::SequenceRecorderConfig config;
    config.baseDirectory = argv[1];
    epi_sculpt::SculptureSequenceRecorder recorder(config);
    assert(recorder.startRecording("allocation-failure"));

    const std::array<std::uint8_t, 4> small{};
    std::array<std::uint8_t, 65 * 64 * 4> large{};
    assert(recorder.recordFrame(1, 1, small.data()));
    recorder.flush();
    const auto before = recorder.stats();
    failAllocationOfSize = large.size();
    assert(!recorder.recordFrame(65, 64, large.data()));
    assert(allocationFailed && failAllocationOfSize == 0);
    const auto after = recorder.stats();
    assert(after.queuedFrameCount == before.queuedFrameCount);
    assert(after.bufferedPixelBytes == before.bufferedPixelBytes);
    assert(after.sessionMetadataBytes == before.sessionMetadataBytes);
    assert(after.recordedFrameCount == before.recordedFrameCount);
    assert(after.droppedFrameCount == before.droppedFrameCount + 1);

    assert(recorder.recordFrame(1, 1, small.data()));
    assert(recorder.stopRecording());
    std::ifstream input(std::filesystem::path(recorder.currentSequenceDirectory()) / "sequence_manifest.json");
    const std::string manifest{std::istreambuf_iterator<char>(input), {}};
    assert(manifest.find("\"attempted_frame_count\": 3") != std::string::npos);
    assert(manifest.find("\"frame_allocation_failure_count\": 1") != std::string::npos);
    assert(manifest.find("\"dropped_frame_count\": 1") != std::string::npos);
    assert(manifest.find("frame_000000.png") != std::string::npos);
    assert(manifest.find("frame_000001.png") == std::string::npos);
    assert(manifest.find("frame_000002.png") != std::string::npos);

    // A stale session and an impossible metadata budget must reject before the
    // long string's private copy is allocated. Use a nonzero stale identity.
    epi_sculpt::SequenceFrameMetadata metadata;
    metadata.presetName.assign(4093, 'p');
    metadata.customTag = "original-tag";
    const auto metadataAllocationSize = metadata.presetName.size() + 1;
    assert(recorder.startRecording("metadata-copy"));
    const auto session = recorder.captureSession();
    assert(session != 0);
    allocationFailed = false;
    failAllocationOfSize = metadataAllocationSize;
    assert(!recorder.recordFrameForSession(session + 1, 1, 1, small.data(), metadata));
    assert(!allocationFailed && failAllocationOfSize == metadataAllocationSize);
    failAllocationOfSize = 0;

    epi_sculpt::SequenceRecorderConfig zeroBudgetConfig;
    zeroBudgetConfig.baseDirectory = argv[1];
    zeroBudgetConfig.maxSessionMetadataBytes = 0;
    epi_sculpt::SculptureSequenceRecorder zeroBudget(zeroBudgetConfig);
    assert(zeroBudget.startRecording("metadata-budget"));
    failAllocationOfSize = metadataAllocationSize;
    assert(!zeroBudget.recordFrame(1, 1, small.data(), metadata));
    assert(!allocationFailed && failAllocationOfSize == metadataAllocationSize);
    failAllocationOfSize = 0;
    const auto rejected = zeroBudget.stats();
    assert(rejected.droppedFrameCount == 1 && rejected.metadataBudgetDroppedFrameCount == 1);
    assert(rejected.queuedFrameCount == 0 && rejected.bufferedPixelBytes == 0);
    assert(rejected.sessionMetadataBytes == 0);
    assert(zeroBudget.stopRecording());

    // This admitted request reaches the owned metadata copy. The target size
    // is distinct from the 4-byte pixel buffer and queue bookkeeping.
    const auto metadataBefore = recorder.stats();
    failAllocationOfSize = metadataAllocationSize;
    assert(!recorder.recordFrameForSession(session, 1, 1, small.data(), metadata));
    assert(allocationFailed && failAllocationOfSize == 0);
    const auto metadataAfter = recorder.stats();
    assert(metadataAfter.queuedFrameCount == metadataBefore.queuedFrameCount);
    assert(metadataAfter.bufferedPixelBytes == metadataBefore.bufferedPixelBytes);
    assert(metadataAfter.sessionMetadataBytes == metadataBefore.sessionMetadataBytes);
    assert(metadataAfter.recordedFrameCount == metadataBefore.recordedFrameCount);
    assert(metadataAfter.droppedFrameCount == metadataBefore.droppedFrameCount + 1);

    // Hold the actual worker before metadata retention, then change the caller's
    // values: the queued task must already own the original snapshot.
    {
        std::lock_guard lock(sinkMutex);
        blockSink = true;
        sinkEntered = false;
        releaseSink = false;
    }
    assert(recorder.recordFrameForSession(session, 1, 1, small.data(), metadata));
    {
        std::unique_lock lock(sinkMutex);
        assert(sinkCondition.wait_for(lock, std::chrono::seconds(5), [] { return sinkEntered; }));
    }
    metadata.presetName = "mutated-preset";
    metadata.customTag = "mutated-tag";
    {
        std::lock_guard lock(sinkMutex);
        releaseSink = true;
        blockSink = false;
        sinkCondition.notify_all();
    }
    assert(recorder.stopRecording());
    std::ifstream metadataInput(std::filesystem::path(recorder.currentSequenceDirectory()) / "sequence_manifest.json");
    const std::string metadataManifest{std::istreambuf_iterator<char>(metadataInput), {}};
    assert(metadataManifest.find("\"attempted_frame_count\": 2") != std::string::npos);
    assert(metadataManifest.find("\"frame_allocation_failure_count\": 1") != std::string::npos);
    assert(metadataManifest.find("\"dropped_frame_count\": 1") != std::string::npos);
    assert(metadataManifest.find("frame_000000.png") == std::string::npos);
    assert(metadataManifest.find("frame_000001.png") != std::string::npos);
    assert(metadataManifest.find(std::string(4093, 'p')) != std::string::npos);
    assert(metadataManifest.find("original-tag") != std::string::npos);
    assert(metadataManifest.find("mutated-preset") == std::string::npos);
    assert(metadataManifest.find("mutated-tag") == std::string::npos);

    // A written image may lack a manifest entry if retention allocation fails.
    // A fresh recorder guarantees its first metadata-vector insertion allocates.
    epi_sculpt::SculptureSequenceRecorder retention(config);
    assert(retention.startRecording("metadata-retention"));
    const std::array<std::uint8_t, 8> retentionPixels{};
    epi_sculpt::SequenceFrameMetadata retentionMetadata;
    retentionMetadata.presetName = "retained-after-failure";
    assert(retention.recordFrame(2, 1, retentionPixels.data(), retentionMetadata));
    retention.flush();
    assert(workerAllocationFailed.load(std::memory_order_relaxed));
    const auto retentionFailed = retention.stats();
    assert(retentionFailed.recordedFrameCount == 1 && retentionFailed.droppedFrameCount == 0);
    assert(retentionFailed.queuedFrameCount == 0 && retentionFailed.bufferedPixelBytes == 0);
    assert(retentionFailed.sessionMetadataBytes == 0);
    assert(retention.recordFrame(1, 1, retentionPixels.data(), retentionMetadata));
    epi_sculpt::SequenceStopOutcome retentionOutcome{};
    assert(retention.stopRecording(&retentionOutcome));
    assert(retentionOutcome.recordedFrameCount == 2 && retentionOutcome.manifestPublished);
    const auto retentionSettled = retention.stats();
    assert(retentionSettled.recordedFrameCount == 2 && retentionSettled.droppedFrameCount == 0);
    assert(retentionSettled.queuedFrameCount == 0 && retentionSettled.bufferedPixelBytes == 0);
    assert(retentionSettled.sessionMetadataBytes > 0);
    std::ifstream retentionInput(std::filesystem::path(retention.currentSequenceDirectory()) / "sequence_manifest.json");
    const std::string retentionManifest{std::istreambuf_iterator<char>(retentionInput), {}};
    assert(retentionManifest.find("\"attempted_frame_count\": 2") != std::string::npos);
    assert(retentionManifest.find("\"written_frame_count\": 2") != std::string::npos);
    assert(retentionManifest.find("\"frame_count\": 1") != std::string::npos);
    assert(retentionManifest.find("\"dropped_frame_count\": 0") != std::string::npos);
    assert(retentionManifest.find("\"metadata_retention_failure_count\": 1") != std::string::npos);
    assert(retentionManifest.find("frame_000000.png") == std::string::npos);
    assert(retentionManifest.find("frame_000001.png") != std::string::npos);
    assert(retentionManifest.find("retained-after-failure") != std::string::npos);

    assert(recorder.startRecording("reset"));
    assert(recorder.stopRecording());
    std::ifstream reset(std::filesystem::path(recorder.currentSequenceDirectory()) / "sequence_manifest.json");
    const std::string resetManifest{std::istreambuf_iterator<char>(reset), {}};
    assert(resetManifest.find("\"frame_allocation_failure_count\": 0") != std::string::npos);
}
