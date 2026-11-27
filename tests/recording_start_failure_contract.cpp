#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <new>
#include <string>

#include "persistence/BinarySessionReader.h"
#include "tracking/TrackingRecorder.h"

namespace {

// Test-only allocation failure keyed to the real recorder's public attempt
// latch. No production injection seam, writer substitute or global OOM needed.
struct InjectedAllocationFailure final : std::bad_alloc {
    const char* what() const noexcept override { return "recording-start probe"; }
};

const mdojo::TrackingRecorder* allocationTarget = nullptr;
bool failAfterAttempt = false;
bool injectionReached = false;

void* allocate(std::size_t bytes) {
    if (allocationTarget &&
        allocationTarget->recordingAttempted() == failAfterAttempt) {
        allocationTarget = nullptr;  // One-shot; unwind and assertions can allocate.
        injectionReached = true;
        throw InjectedAllocationFailure{};
    }
    if (void* memory = std::malloc(bytes == 0 ? 1 : bytes)) return memory;
    throw std::bad_alloc{};
}

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

std::size_t descriptorCount() {
#ifdef __linux__
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& entry :
         std::filesystem::directory_iterator("/proc/self/fd")) ++count;
    return count;
#else
    return 0;  // Descriptor observation is Linux-only; file/state checks are portable.
#endif
}

bool checkAllocationFailure(const std::filesystem::path& root, bool afterAttempt) {
    mdojo::TrackingRecorder recorder;
    // Long enough to force both cfg.outputDirectory's preparation copy and
    // the writer's own config copy out of small-string storage.
    const auto directory = root / std::string(64, afterAttempt ? 'a' : 'b');
    const std::string path = directory.string();
    const auto descriptors = descriptorCount();
    bool originalException = false;
    injectionReached = false;
    failAfterAttempt = afterAttempt;
    allocationTarget = &recorder;
    try {
        recorder.begin(path);
    } catch (const InjectedAllocationFailure&) {
        originalException = true;
    } catch (...) {
        allocationTarget = nullptr;
        throw;
    }
    allocationTarget = nullptr;

    if (!expect(injectionReached && originalException,
                "exact injected exception must escape at the selected attempt boundary") ||
        !expect(recorder.recordingAttempted() == afterAttempt,
                "writer attempt latch does not match the injected phase") ||
        !expect(!recorder.recording() && !std::filesystem::exists(directory),
                "early allocation failure must not acquire a recording/file") ||
        !expect(descriptorCount() == descriptors, "failed startup leaked a descriptor") ||
        !expect(recorder.recordingFailed() == afterAttempt,
                "writer-start exception must latch recording failure") ||
        !expect(recorder.failureStage() == (afterAttempt
                    ? mdojo::RecordingFailureStage::Start : mdojo::RecordingFailureStage::None),
                "failure phase must distinguish preparation from writer startup")) return false;

    if (!expect(recorder.end() == !afterAttempt && recorder.end() == !afterAttempt,
                "repeated end must retain attempted failure or no-attempt success") ||
        !expect(recorder.completedFilePath().empty() && recorder.completedSessionId() == 0,
                "startup exception must not publish completed identity")) return false;
    if (afterAttempt) {
        if (!expect(!recorder.begin(path), "failed writer attempt must prohibit restart") ||
            !expect(recorder.failureStage() == mdojo::RecordingFailureStage::Start,
                    "end/retry must preserve the first Start failure") ||
            !expect(!std::filesystem::exists(directory), "retry created a recording directory")) {
            return false;
        }
    }
    return true;
}

bool checkOrdinaryFailure(const std::filesystem::path& root) {
    const auto blocker = root / "regular-file";
    { std::ofstream out(blocker); out << "retained"; }
    mdojo::TrackingRecorder recorder;
    return expect(!recorder.begin((blocker / "child").string()),
                  "regular-file parent must reject recording startup") &&
           expect(recorder.recordingAttempted() && recorder.recordingFailed() &&
                      recorder.failureStage() == mdojo::RecordingFailureStage::Start,
                  "ordinary writer rejection lost Start provenance") &&
           expect(!recorder.end() && !recorder.end() &&
                      recorder.failureStage() == mdojo::RecordingFailureStage::Start,
                  "ordinary start failure must survive repeated end") &&
           expect(recorder.completedFilePath().empty() && recorder.completedSessionId() == 0,
                  "ordinary start failure published completed identity");
}

bool checkHealthyRecording(const std::filesystem::path& root) {
    mdojo::TrackingRecorder recorder;
    if (!expect(recorder.end() && !recorder.recordingAttempted(),
                "no-attempt end must succeed without starting recording") ||
        !expect(recorder.begin((root / "healthy").string()), "healthy startup failed") ||
        !expect(!recorder.begin((root / "duplicate").string()) && recorder.recording() &&
                    !recorder.recordingFailed(), "duplicate begin poisoned the active writer")) {
        return false;
    }
    mdojo::TrackingFrame frame;
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    for (std::uint64_t i = 0; i < 2; ++i) {
        frame.frameIndex = i;
        frame.appTimeSeconds = static_cast<double>(i) * .02;
        frame.sourceTimestampNs = static_cast<std::int64_t>(i * 20'000'000);
        recorder.observe(frame);
    }
    if (!expect(recorder.end() && recorder.end() && !recorder.recordingFailed() &&
                    recorder.failureStage() == mdojo::RecordingFailureStage::None,
                "healthy recording finalization failed") ||
        !expect(recorder.completedSessionId() != 0 && recorder.framesWritten() == 2,
                "healthy recording lost identity or frame count")) return false;
    const auto read = mdojo::readBinarySessionFrames(recorder.completedFilePath());
    return expect(read.ok && !read.droppedTrailingChunk && read.frames.size() == 2 &&
                      read.identity.sessionId == recorder.completedSessionId() &&
                      read.frames[0].frameIndex == 0 && read.frames[1].frameIndex == 1 &&
                      read.frames[1].appTimeSeconds == frame.appTimeSeconds &&
                      read.frames[1].sourceTimestampNs == frame.sourceTimestampNs &&
                      read.frames[1].sourceKind == frame.sourceKind,
                  "production reader could not reopen intact healthy recording");
}

}  // namespace

void* operator new(std::size_t bytes) { return allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocate(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::fprintf(stderr, "usage: recording_start_failure_contract <owned-fixture-directory>\n");
        return 1;
    }
    const std::filesystem::path root(argv[1]);
    std::filesystem::create_directories(root);
    // Reproduction first: on the old recorder this reaches the writer, throws
    // the original exception and fails specifically on missing failure health.
    if (!checkAllocationFailure(root, true) || !checkAllocationFailure(root, false) ||
        !checkOrdinaryFailure(root) || !checkHealthyRecording(root)) return 1;
    std::printf("recording start failure contract ok (writer/preparation faults, ordinary rejection, round trip)\n");
    return 0;
} catch (const std::exception& error) {
    allocationTarget = nullptr;
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
