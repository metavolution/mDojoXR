#include "../../3dEpiSculpTMorph/SculptureSequenceRecorder.h"

#include <array>
#include <atomic>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
std::mutex sinkMutex;
std::condition_variable sinkCondition;
bool blockSink = false;
bool enteredSink = false;
bool releaseSink = false;
void waitForSink() {
    std::unique_lock lock(sinkMutex);
    assert(sinkCondition.wait_for(lock, std::chrono::seconds(5), [] { return enteredSink; }));
}
void unblockSink() {
    std::lock_guard lock(sinkMutex);
    releaseSink = true;
    sinkCondition.notify_all();
}
}

extern "C" int stbi_write_png(const char*, int width, int, int, const void*, int) {
    std::unique_lock lock(sinkMutex);
    if (blockSink && !enteredSink) {
        enteredSink = true;
        sinkCondition.notify_all();
        sinkCondition.wait(lock, [] { return releaseSink; });
    }
    // Test-only C++ sink: exercise the recorder's real exception boundary.
    if (width == 3) throw std::runtime_error("injected PNG sink failure");
    if (width == 4) throw 17;
    return width == 2 ? 0 : 1;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    using namespace epi_sculpt;
    namespace fs = std::filesystem;
    const std::array<std::uint8_t, 8> pixels{};
    SequenceRecorderConfig config;
    config.baseDirectory = argv[1];
    config.writeManifest = false;

    // Derive the charge from the public ledger, avoiding assumptions about the
    // implementation's private record size and the standard library's SSO.
    SculptureSequenceRecorder probe(config);
    assert(probe.startRecording("probe"));
    assert(probe.recordFrame(1, 1, pixels.data()));
    probe.flush();
    const auto charge = probe.stats().sessionMetadataBytes;
    assert(charge > 0);
    assert(probe.stopRecording());

    config.maxSessionMetadataBytes = 0;
    SculptureSequenceRecorder zero(config);
    assert(zero.startRecording("zero"));
    assert(!zero.recordFrame(1, 1, pixels.data()));
    auto stats = zero.stats();
    assert(stats.sessionMetadataBytes == 0 && stats.queuedFrameCount == 0);
    assert(stats.droppedFrameCount == 1 && stats.metadataBudgetDroppedFrameCount == 1);
    assert(zero.stopRecording());

    config.maxSessionMetadataBytes = charge - 1;
    SculptureSequenceRecorder insufficient(config);
    assert(insufficient.startRecording("insufficient"));
    assert(!insufficient.recordFrame(1, 1, pixels.data()));
    stats = insufficient.stats();
    assert(stats.sessionMetadataBytes == 0 && stats.metadataBudgetDroppedFrameCount == 1);
    assert(insufficient.stopRecording());

    config.maxSessionMetadataBytes = charge * 2;
    config.writeManifest = true;
    SculptureSequenceRecorder recorder(config);
    assert(recorder.startRecording("ledger"));
    {
        std::lock_guard lock(sinkMutex);
        blockSink = true;
        enteredSink = false;
        releaseSink = false;
    }
    // Hold the active failing PNG, then queue a successful frame behind it.
    assert(recorder.recordFrame(2, 1, pixels.data()));
    waitForSink();
    assert(recorder.stats().sessionMetadataBytes == charge);
    assert(recorder.recordFrame(1, 1, pixels.data()));
    stats = recorder.stats();
    assert(stats.queuedFrameCount == 1 && stats.sessionMetadataBytes == 2 * charge);
    assert(!recorder.recordFrame(1, 1, pixels.data()));
    assert(recorder.stats().metadataBudgetDroppedFrameCount == 1);
    unblockSink();
    recorder.flush();
    stats = recorder.stats();
    assert(stats.sessionMetadataBytes == charge && stats.bufferedPixelBytes == 0);
    assert(stats.recordedFrameCount == 1 && stats.droppedFrameCount == 2);
    assert(recorder.stopRecording());
    std::ifstream manifest(fs::path(recorder.currentSequenceDirectory()) / "sequence_manifest.json");
    const std::string json{std::istreambuf_iterator<char>(manifest), {}};
    assert(json.find("\"frame_count\": 1") != std::string::npos);
    assert(json.find("\"written_frame_count\": 1") != std::string::npos);
    assert(json.find("\"dropped_frame_count\": 2") != std::string::npos);
    assert(json.find("\"metadata_budget_rejected_count\": 1") != std::string::npos);
    assert(json.find("\"buffer_budget_rejected_count\": 0") != std::string::npos);
    assert(json.find("\"frame_write_failure_count\": 1") != std::string::npos);
    assert(json.find("\"metadata_retention_failure_count\": 0") != std::string::npos);
    assert(json.find("frame_000001.png") != std::string::npos);
    assert(json.find("frame_000000.png") == std::string::npos);
    assert(recorder.startRecording("restart"));
    stats = recorder.stats();
    assert(stats.sessionMetadataBytes == 0 && stats.droppedFrameCount == 0);
    assert(stats.metadataBudgetDroppedFrameCount == 0);
    assert(recorder.stopRecording());
    std::ifstream restartedManifest(fs::path(recorder.currentSequenceDirectory()) / "sequence_manifest.json");
    const std::string restartedJson{std::istreambuf_iterator<char>(restartedManifest), {}};
    assert(restartedJson.find("\"dropped_frame_count\": 0") != std::string::npos);
    assert(restartedJson.find("\"metadata_budget_rejected_count\": 0") != std::string::npos);
    assert(restartedJson.find("\"frame_write_failure_count\": 0") != std::string::npos);

    // Both exception classes must settle the actual worker's accounting and
    // allow it to process the next frame and a later recording session.
    SequenceRecorderConfig exceptionConfig;
    exceptionConfig.baseDirectory = argv[1];
    const std::array<std::uint8_t, 16> exceptionPixels{};
    for (const int failingWidth : {3, 4}) {
        SculptureSequenceRecorder exceptionRecorder(exceptionConfig);
        assert(exceptionRecorder.startRecording(failingWidth == 3 ? "standard-exception" : "unknown-exception"));
        SequenceFrameMetadata metadata;
        metadata.presetName = "surviving-preset";
        assert(exceptionRecorder.recordFrame(static_cast<std::uint32_t>(failingWidth), 1,
                                             exceptionPixels.data(), metadata));
        exceptionRecorder.flush();
        const auto failed = exceptionRecorder.stats();
        assert(failed.recordedFrameCount == 0 && failed.droppedFrameCount == 1);
        assert(failed.queuedFrameCount == 0 && failed.bufferedPixelBytes == 0);
        assert(failed.sessionMetadataBytes == 0);

        assert(exceptionRecorder.recordFrame(1, 1, exceptionPixels.data(), metadata));
        SequenceStopOutcome exceptionOutcome{};
        assert(exceptionRecorder.stopRecording(&exceptionOutcome));
        assert(exceptionOutcome.recordedFrameCount == 1 && exceptionOutcome.manifestPublished);
        const auto settled = exceptionRecorder.stats();
        assert(settled.recordedFrameCount == 1 && settled.droppedFrameCount == 1);
        assert(settled.queuedFrameCount == 0 && settled.bufferedPixelBytes == 0);
        assert(settled.sessionMetadataBytes > 0);
        std::ifstream exceptionManifest(fs::path(exceptionRecorder.currentSequenceDirectory()) / "sequence_manifest.json");
        const std::string exceptionJson{std::istreambuf_iterator<char>(exceptionManifest), {}};
        assert(exceptionJson.find("\"attempted_frame_count\": 2") != std::string::npos);
        assert(exceptionJson.find("\"frame_count\": 1") != std::string::npos);
        assert(exceptionJson.find("\"written_frame_count\": 1") != std::string::npos);
        assert(exceptionJson.find("\"dropped_frame_count\": 1") != std::string::npos);
        assert(exceptionJson.find("\"frame_write_failure_count\": 1") != std::string::npos);
        assert(exceptionJson.find("frame_000000.png") == std::string::npos);
        assert(exceptionJson.find("frame_000001.png") != std::string::npos);
        assert(exceptionJson.find("surviving-preset") != std::string::npos);
        assert(exceptionRecorder.startRecording("exception-restart"));
        assert(exceptionRecorder.recordFrame(1, 1, exceptionPixels.data()));
        assert(exceptionRecorder.stopRecording(&exceptionOutcome));
        assert(exceptionOutcome.recordedFrameCount == 1 && exceptionOutcome.manifestPublished);
    }

    // A new session cannot reuse the recorder while the old worker is draining.
    config.writeManifest = true;
    SculptureSequenceRecorder pending(config);
    assert(pending.startRecording("pending-stop"));
    const auto oldSession = pending.captureSession();
    assert(oldSession != 0);
    {
        std::lock_guard lock(sinkMutex);
        blockSink = true;
        enteredSink = false;
        releaseSink = false;
    }
    assert(pending.recordFrame(1, 1, pixels.data()));
    waitForSink();
    SequenceStopOutcome outcome{};
    bool stopped = false;
    std::atomic<bool> stopFinished{false};
    std::thread stopper([&] {
        stopped = pending.stopRecording(&outcome);
        stopFinished.store(true, std::memory_order_release);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (pending.isRecording() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    assert(!pending.isRecording());
    assert(!stopFinished.load(std::memory_order_acquire));
    assert(!pending.startRecording("premature-restart"));
    assert(!pending.recordFrameForSession(oldSession, 1, 1, pixels.data()));
    assert(!stopFinished.load(std::memory_order_acquire));
    unblockSink();
    stopper.join();
    assert(stopped && outcome.recordedFrameCount == 1);
    assert(outcome.manifestPublished && outcome.scriptPublished);
    std::ifstream stoppedManifest(fs::path(pending.currentSequenceDirectory()) / "sequence_manifest.json");
    const std::string stoppedJson{std::istreambuf_iterator<char>(stoppedManifest), {}};
    assert(stoppedJson.find("\"attempted_frame_count\": 1") != std::string::npos);
    assert(stoppedJson.find("\"frame_count\": 1") != std::string::npos);
    outcome = {42, true, true};
    assert(!pending.stopRecording(&outcome));
    assert(outcome.recordedFrameCount == 0 && !outcome.manifestPublished && !outcome.scriptPublished);
    assert(pending.startRecording("after-stop"));
    const auto newSession = pending.captureSession();
    assert(newSession != 0 && newSession != oldSession);
    assert(pending.recordFrameForSession(newSession, 1, 1, pixels.data()));
    assert(pending.stopRecording(&outcome));
    assert(outcome.recordedFrameCount == 1 && outcome.manifestPublished);

    config.writeManifest = true;
    SculptureSequenceRecorder artifacts(config);
    assert(artifacts.startRecording("script-failure"));
    const auto artifactDir = fs::path(artifacts.currentSequenceDirectory());
    fs::create_directory(artifactDir / "export_video.sh");
    assert(artifacts.stopRecording(&outcome));
    assert(outcome.manifestPublished && !outcome.scriptPublished);
    assert(fs::is_regular_file(artifactDir / "sequence_manifest.json"));
    assert(artifacts.startRecording("script-success"));
    const auto successDir = fs::path(artifacts.currentSequenceDirectory());
    assert(artifacts.stopRecording(&outcome));
    assert(outcome.manifestPublished && outcome.scriptPublished);
    assert(fs::is_regular_file(successDir / "export_video.sh"));
    assert(artifacts.startRecording("manifest-failure"));
    fs::create_directory(fs::path(artifacts.currentSequenceDirectory()) / "sequence_manifest.json");
    assert(!artifacts.stopRecording(&outcome));
    assert(!outcome.manifestPublished && !outcome.scriptPublished);

    config.maxBufferedPixelBytes = 3;
    config.maxSessionMetadataBytes = charge;
    SculptureSequenceRecorder pixelLimited(config);
    assert(pixelLimited.startRecording("pixel-limit"));
    assert(!pixelLimited.recordFrame(1, 1, pixels.data()));
    stats = pixelLimited.stats();
    assert(stats.sessionMetadataBytes == 0 && stats.droppedFrameCount == 1);
    assert(stats.metadataBudgetDroppedFrameCount == 0);
    assert(pixelLimited.stopRecording());

    // A GPU readback can arrive after stop and even after a new start. It must
    // not be attributed to whichever sequence happens to be active then.
    config.maxBufferedPixelBytes = 8;
    config.maxSessionMetadataBytes = charge * 2;
    config.writeManifest = false;
    SculptureSequenceRecorder sessions(config);
    assert(sessions.captureSession() == 0);
    assert(sessions.startRecording("capture-a"));
    const auto first = sessions.captureSession();
    assert(first != 0);
    assert(!sessions.startRecording("already-active"));
    assert(sessions.captureSession() == first);
    auto deliver = [&](std::uint64_t session) {
        return sessions.recordFrameForSession(session, 1, 1, pixels.data());
    };
    assert(deliver(first));
    sessions.flush();
    assert(sessions.stopRecording());
    assert(sessions.captureSession() == 0);
    assert(!deliver(first));
    assert(sessions.startRecording("capture-b"));
    const auto second = sessions.captureSession();
    assert(second != 0 && second != first);
    assert(!deliver(first));
    assert(!deliver(0));
    assert(sessions.stats().recordedFrameCount == 0);
    assert(deliver(second));
    sessions.flush();
    assert(sessions.stats().recordedFrameCount == 1);
    assert(sessions.stopRecording());
}
