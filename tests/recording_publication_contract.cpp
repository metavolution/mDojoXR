// Successful native close and completed-identity publication are one transaction.
// This executable owns its allocator fault; production exposes no injection API.
#include <array>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <new>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "persistence/BinarySessionReader.h"
#include "tracking/TrackingRecorder.h"

namespace {

struct PublicationAllocationFailure final : std::bad_alloc {
    const char* what() const noexcept override { return "recording-publication probe"; }
};

struct Probe {
    const mdojo::TrackingRecorder* recorder = nullptr;
    int fd = -1;
    bool inject = false;
    bool reached = false;
    bool descriptorClosed = false;
    bool healthyBeforePublication = false;
    std::size_t allocationBytes = 0;
};

Probe probe;

void* allocate(std::size_t bytes) {
    if (probe.recorder && !probe.recorder->recording()) {
        const auto* recorder = probe.recorder;
        probe.recorder = nullptr; // One shot: unwind/assertions may allocate.
        probe.reached = true;
        probe.allocationBytes = bytes;
        probe.healthyBeforePublication = !recorder->recordingFailed() &&
            recorder->failureStage() == mdojo::RecordingFailureStage::None &&
            recorder->framesWritten() == 2 && recorder->completedFilePath().empty() &&
            recorder->completedSessionId() == 0;
        struct stat state{};
        errno = 0;
        probe.descriptorClosed = fstat(probe.fd, &state) == -1 && errno == EBADF;
        if (probe.inject) throw PublicationAllocationFailure{};
    }
    if (void* memory = std::malloc(bytes == 0 ? 1 : bytes)) return memory;
    throw std::bad_alloc{};
}

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

std::size_t descriptorCount() {
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& entry :
         std::filesystem::directory_iterator("/proc/self/fd")) ++count;
    return count;
}

// Match the native file identity, not an assumed descriptor number or the
// recorder's still-unpublished completed path. All discovery precedes arming.
int recordingDescriptor(const std::filesystem::path& path) {
    struct stat named{};
    if (stat(path.c_str(), &named) != 0) return -1;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) {
        const std::string name = entry.path().filename().string();
        char* end = nullptr;
        const long value = std::strtol(name.c_str(), &end, 10);
        if (end == name.c_str() || *end != '\0' || value < 0 || value > INT_MAX) continue;
        const int fd = static_cast<int>(value);
        struct stat live{};
        if (fstat(fd, &live) == 0 && S_ISREG(live.st_mode) &&
            live.st_dev == named.st_dev && live.st_ino == named.st_ino) return fd;
    }
    return -1;
}

mdojo::TrackingFrame makeFrame(std::uint64_t index, bool alreadyFlushed) {
    mdojo::TrackingFrame frame{};
    frame.frameIndex = index;
    frame.appTimeSeconds = static_cast<double>(index) * (alreadyFlushed
        ? mdojo::BinarySessionWriter::kDefaultChunkIntervalSec : .02);
    frame.sourceTimestampNs = static_cast<std::int64_t>(frame.appTimeSeconds * 1'000'000'000.0);
    frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    frame.rightControllerTracked = 1;
    frame.rightControllerPose.position[0] = static_cast<float>(index) * .1f;
    return frame;
}

bool checkCase(const std::filesystem::path& root, bool inject, bool alreadyFlushed) {
    // The long path forces completed-path storage beyond small-string capacity.
    const auto directory = root / (inject ? "fault" : "healthy") /
        (alreadyFlushed ? "flushed" : "buffered") / std::string(64, 'p');
    const std::string directoryText = directory.string();
    const auto descriptors = descriptorCount();
    bool ok = true;
    {
        mdojo::TrackingRecorder recorder;
        if (!expect(recorder.begin(directoryText), "recording startup failed")) return false;
        std::filesystem::path recordingPath;
        std::size_t fileCount = 0;
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            recordingPath = entry.path();
            ++fileCount;
        }
        if (!expect(fileCount == 1, "startup did not create one owned recording")) return false;
        const std::string path = recordingPath.string();
        const int fd = recordingDescriptor(recordingPath);
        if (!expect(fd >= 0, "could not identify the actual recording descriptor")) return false;

        const std::array frames{makeFrame(0, alreadyFlushed), makeFrame(1, alreadyFlushed)};
        std::array<unsigned char, sizeof(frames)> original{};
        std::memcpy(original.data(), frames.data(), sizeof(frames));
        for (const auto& frame : frames) recorder.observe(frame);
        if (!expect(recorder.recording() && !recorder.recordingFailed() &&
                        recorder.framesWritten() == (alreadyFlushed ? 2u : 0u) &&
                        recorder.completedFilePath().empty() && recorder.completedSessionId() == 0,
                    "publication probe did not start from healthy unpublished evidence")) return false;

        probe = {.recorder = &recorder, .fd = fd, .inject = inject};
        bool ended = false;
        bool exactException = false;
        try {
            ended = recorder.end();
        } catch (const PublicationAllocationFailure&) {
            exactException = true;
        } catch (...) {
            probe.recorder = nullptr;
            throw;
        }
        const Probe observed = probe;
        probe = {};
        ok &= expect(observed.reached && observed.healthyBeforePublication &&
                         observed.descriptorClosed && observed.allocationBytes >= path.size() + 1,
                     "allocation fault missed healthy completed-path publication after real close");
        ok &= expect(exactException == inject && ended == !inject,
                     "publication did not preserve the original exception/result contract");
        ok &= expect(!recorder.recording() && recorder.recordingAttempted() &&
                         recorder.framesWritten() == 2 && descriptorCount() == descriptors,
                     "publication failure changed flushed counts or retained a native descriptor");
        if (inject) {
            ok &= expect(recorder.recordingFailed() &&
                             recorder.failureStage() == mdojo::RecordingFailureStage::Finalize &&
                             recorder.completedFilePath().empty() && recorder.completedSessionId() == 0,
                         "publication failure did not latch Finalize with no completed identity");
            recorder.observe(makeFrame(2, alreadyFlushed));
            ok &= expect(!recorder.end() && !recorder.end() &&
                             !recorder.begin(directoryText + "/retry") &&
                             recorder.failureStage() == mdojo::RecordingFailureStage::Finalize &&
                             recorder.completedFilePath().empty() && recorder.completedSessionId() == 0 &&
                             recorder.framesWritten() == 2 &&
                             !std::filesystem::exists(directory / "retry"),
                         "failed publication became success on end/retry or lost its first cause");
        } else {
            ok &= expect(recorder.end() && !recorder.recordingFailed() &&
                             recorder.failureStage() == mdojo::RecordingFailureStage::None &&
                             recorder.completedFilePath() == path && recorder.completedSessionId() != 0,
                         "healthy publication did not retain stable completed identity");
        }
        ok &= expect(std::memcmp(original.data(), frames.data(), sizeof(frames)) == 0,
                     "completion changed supplied canonical evidence bytes");
        const auto read = mdojo::readBinarySessionFrames(path);
        ok &= expect(read.ok && !read.droppedTrailingChunk && read.frames.size() == 2 &&
                         read.identity.sessionId != 0 &&
                         (inject || read.identity.sessionId == recorder.completedSessionId()),
                     "native recording did not remain valid after publication");
        for (std::size_t i = 0; i < read.frames.size() && i < frames.size(); ++i) {
            ok &= expect(std::memcmp(&read.frames[i], &frames[i], sizeof(frames[i])) == 0,
                         "retained recording differs from authored frame bytes");
        }
    }
    ok &= expect(descriptorCount() == descriptors, "recorder destruction leaked a descriptor");
    std::printf("%s: %s / %s\n", ok ? "PASS" : "FAIL", inject ? "publication-fault" : "healthy",
                alreadyFlushed ? "flushed" : "buffered");
    return ok;
}

struct FixtureDirectory {
    std::filesystem::path path;
    ~FixtureDirectory() {
        probe = {};
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

} // namespace

void* operator new(std::size_t bytes) { return allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocate(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::fprintf(stderr, "usage: recording_publication_contract <owned-fixture-directory>\n");
        return 1;
    }
    std::filesystem::create_directories(argv[1]);
    std::string pattern = (std::filesystem::absolute(argv[1]) / "publication-XXXXXX").string();
    if (!expect(mkdtemp(pattern.data()) != nullptr, "could not create owned fixture")) return 1;
    FixtureDirectory fixture{pattern};
    bool ok = true;
    for (const bool alreadyFlushed : {false, true}) {
        ok &= checkCase(fixture.path, true, alreadyFlushed);
        ok &= checkCase(fixture.path, false, alreadyFlushed);
    }
    if (ok) std::puts("recording_publication_contract: OK");
    return ok ? 0 : 1;
} catch (const std::exception& error) {
    probe = {};
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
