#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <new>
#include <string>

#ifndef _WIN32
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "persistence/BinarySessionReader.h"
#include "tracking/TrackingRecorder.h"

namespace {

bool failNextAllocation = false;
bool injectionReached = false;
bool failedBeforeCleanup = false;
const mdojo::BinarySessionWriter* observedWriter = nullptr;

void armCleanupFault(const mdojo::BinarySessionWriter* writer = nullptr) {
    observedWriter = writer;
    injectionReached = false;
    failedBeforeCleanup = false;
    failNextAllocation = true;
}

void* allocate(std::size_t bytes) {
    if (failNextAllocation) {
        failNextAllocation = false;  // One-shot: assertions/unwinding can allocate.
        injectionReached = true;
        failedBeforeCleanup = observedWriter && observedWriter->failed() &&
            !observedWriter->isActive();
        observedWriter = nullptr;
        throw std::bad_alloc{};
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
    return 0;
#endif
}

bool checkExplicitFault(const std::filesystem::path& root) {
    mdojo::BinarySessionWriter::Config config;
    config.outputDirectory = (root / "explicit").string();
    const auto descriptors = descriptorCount();
    mdojo::BinarySessionWriter writer;
    if (!expect(writer.beginSession(config), "explicit writer startup failed")) return false;
    const std::string path = writer.filePath();
    bool escaped = false;
    bool ended = true;
    armCleanupFault(&writer);
    try { ended = writer.endSession(); }
    catch (...) { escaped = true; }
    failNextAllocation = false;
    observedWriter = nullptr;
    bool ok = expect(injectionReached, "empty cleanup allocation fault was not reached");
    ok &= expect(failedBeforeCleanup, "writer was not failed/inactive before cleanup");
    ok &= expect(!escaped && !ended, "empty cleanup escaped or reported success");
    ok &= expect(writer.failed() && !writer.isActive() &&
                     !writer.endSession() && !writer.endSession(),
                 "empty failure did not survive repeated end");
    ok &= expect(writer.filePath().empty(), "empty failure retained a usable path");
    ok &= expect(descriptorCount() == descriptors, "empty cleanup leaked a descriptor");
    // Deletion may fail, but the retained orphan must not become completed evidence.
    ok &= expect(std::filesystem::exists(path), "fault did not interrupt artifact removal");
    std::filesystem::remove(path);
    return ok;
}

bool checkRecorderFault(const std::filesystem::path& root) {
    const std::string directory = (root / "recorder").string();
    const auto descriptors = descriptorCount();
    mdojo::TrackingRecorder recorder;
    if (!expect(recorder.begin(directory), "recorder startup failed")) return false;
    bool escaped = false;
    bool ended = true;
    armCleanupFault();
    try { ended = recorder.end(); }
    catch (...) { escaped = true; }
    failNextAllocation = false;
    bool ok = expect(injectionReached, "recorder cleanup fault was not reached");
    ok &= expect(!escaped && !ended && recorder.recordingFailed() && !recorder.recording(),
                 "recorder cleanup escaped or lost failed/inactive state");
    ok &= expect(recorder.failureStage() == mdojo::RecordingFailureStage::Finalize &&
                     !recorder.end() && !recorder.end() &&
                     recorder.failureStage() == mdojo::RecordingFailureStage::Finalize,
                 "recorder lost first Finalize failure");
    ok &= expect(recorder.completedFilePath().empty() && recorder.completedSessionId() == 0,
                 "empty recorder published completed identity");
    ok &= expect(descriptorCount() == descriptors, "recorder cleanup leaked a descriptor");
    return ok;
}

bool checkDestructorFault(const std::filesystem::path& root) {
#ifndef _WIN32
    const std::string directory = (root / "destructor").string();
    const pid_t child = fork();
    if (child < 0) return expect(false, "could not fork destructor probe");
    if (child == 0) {
        // Avoid an abort/core dump on the old implementation; preserve a distinct
        // status proving that the noexcept destructor tried to terminate.
        std::set_terminate([] { std::_Exit(86); });
        const auto descriptors = descriptorCount();
        {
            mdojo::BinarySessionWriter writer;
            mdojo::BinarySessionWriter::Config config;
            config.outputDirectory = directory;
            if (!writer.beginSession(config)) std::_Exit(2);
            armCleanupFault(&writer);
        }
        failNextAllocation = false;
        observedWriter = nullptr;
        std::_Exit(injectionReached && failedBeforeCleanup &&
                       descriptorCount() == descriptors ? 0 : 3);
    }
    int status = 0;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    return expect(waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
                  "empty writer destructor terminated or missed the cleanup fault");
#else
    (void)root;
    std::fprintf(stderr, "SKIP: destructor subprocess probe requires POSIX\n");
    return true;
#endif
}

bool checkOrdinaryAndHealthy(const std::filesystem::path& root) {
    mdojo::BinarySessionWriter::Config config;
    config.outputDirectory = (root / "ordinary").string();
    mdojo::BinarySessionWriter writer;
    if (!expect(writer.beginSession(config), "ordinary empty startup failed")) return false;
    const std::string emptyPath = writer.filePath();
    if (!expect(!writer.endSession() && !writer.endSession() && writer.failed() &&
                    !writer.isActive() && writer.filePath().empty() &&
                    !std::filesystem::exists(emptyPath),
                "ordinary empty discard changed")) return false;

    mdojo::TrackingRecorder recorder;
    if (!expect(recorder.begin((root / "healthy").string()), "healthy startup failed")) return false;
    mdojo::TrackingFrame frame;
    frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    for (std::uint64_t i = 0; i < 2; ++i) {
        frame.frameIndex = i;
        frame.appTimeSeconds = static_cast<double>(i) * .02;
        frame.sourceTimestampNs = static_cast<std::int64_t>(i * 20'000'000);
        recorder.observe(frame);
    }
    if (!expect(recorder.end() && recorder.end() && !recorder.recordingFailed() &&
                    recorder.failureStage() == mdojo::RecordingFailureStage::None &&
                    recorder.completedSessionId() != 0,
                "healthy completion changed")) return false;
    const auto read = mdojo::readBinarySessionFrames(recorder.completedFilePath());
    return expect(read.ok && !read.droppedTrailingChunk && read.frames.size() == 2 &&
                      read.identity.sessionId == recorder.completedSessionId() &&
                      read.frames[0].frameIndex == 0 && read.frames[1].frameIndex == 1 &&
                      read.frames[1].appTimeSeconds == frame.appTimeSeconds &&
                      read.frames[1].sourceTimestampNs == frame.sourceTimestampNs &&
                      read.frames[1].sourceKind == frame.sourceKind,
                  "production reader failed healthy identity/frame round trip");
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
        std::fprintf(stderr, "usage: empty_recording_cleanup_contract <owned-fixture-directory>\n");
        return 1;
    }
    // Force path construction to allocate; arm only after real file acquisition.
    const auto root = std::filesystem::path(argv[1]) / std::string(64, 'e');
    std::filesystem::create_directories(root);
    bool ok = checkExplicitFault(root);
    ok &= checkRecorderFault(root);
    ok &= checkDestructorFault(root);
    ok &= checkOrdinaryAndHealthy(root);
    if (!ok) return 1;
    std::printf("empty recording cleanup contract ok (explicit, recorder, destructor, healthy)\n");
    return 0;
} catch (const std::exception& error) {
    failNextAllocation = false;
    observedWriter = nullptr;
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
