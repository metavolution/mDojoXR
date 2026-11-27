// Linux/GNU-linker contract: fail FILE adoption after real exclusive creation.
// All fault state belongs to this executable; production exposes no test API.
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "persistence/BinarySessionReader.h"
#include "tracking/TrackingRecorder.h"

namespace {

struct Probe {
    const char* directoryPrefix = nullptr;
    bool reached = false;
    bool actualEmptyFile = false;
    int fd = -1;
    struct stat identity{};
    char path[PATH_MAX]{};
};

Probe probe;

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

struct FailureObservation {
    Probe acquired;
    bool closed = false;
};

FailureObservation observeFailure() {
    // No allocation or descriptor-opening operation between begin's return and
    // this fstat: a later reader/iterator must not reuse and disguise the number.
    FailureObservation result{probe, false};
    probe = {};
    struct stat state{};
    errno = 0;
    const int status = fstat(result.acquired.fd, &state);
    result.closed = status == -1 && errno == EBADF;
    return result;
}

bool checkReleased(const FailureObservation& observation, std::size_t before) {
    const auto& acquired = observation.acquired;
    bool ok = expect(acquired.reached && acquired.fd >= 0 && acquired.actualEmptyFile,
                     "fdopen fault did not reach a real empty recording file");
    ok &= expect(observation.closed, "fdopen rejection leaked its descriptor");
    ok &= expect(descriptorCount() == before, "fdopen rejection changed descriptor count");
    if (acquired.reached) {
        ok &= expect(!std::filesystem::exists(acquired.path),
                     "fdopen rejection retained its newly created file");
    }
    // Make deliberate leaking test variants safe without hiding their failure.
    if (!observation.closed && acquired.fd >= 0) {
        struct stat live{};
        if (fstat(acquired.fd, &live) == 0 && live.st_dev == acquired.identity.st_dev &&
            live.st_ino == acquired.identity.st_ino) close(acquired.fd);
    }
    return ok;
}

bool checkWriterCollision(const std::filesystem::path& root) {
    const auto directory = root / "writer";
    std::filesystem::create_directory(directory);
    const auto sentinelPath = directory / "session_4242.mdojoxr";
    const auto candidatePath = directory / "session_4242_1.mdojoxr";
    const std::string sentinel = "preserve-existing-recording";
    {
        std::ofstream stream(sentinelPath, std::ios::binary);
        stream << sentinel;
        if (!expect(static_cast<bool>(stream), "could not create collision sentinel")) return false;
    }
    const std::string prefix = directory.string() + '/';
    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config config;
    config.outputDirectory = directory.string();
    config.sessionIdOverride = 4242;
    const auto before = descriptorCount();
    probe.directoryPrefix = prefix.c_str();
    const bool started = writer.beginSession(config);
    const FailureObservation observation = observeFailure();
    bool ok = checkReleased(observation, before);
    ok &= expect(!started && writer.failed() && !writer.isActive(),
                 "writer conversion failure did not retain failed/inactive state");
    ok &= expect(writer.filePath().empty() && writer.sessionId() == 0 &&
                     writer.framesWritten() == 0 && writer.chunksWritten() == 0,
                 "writer conversion failure published identity or frame counts");
    ok &= expect(!writer.endSession() && !writer.endSession(),
                 "writer lost failure across repeated finalization");
    ok &= expect(observation.acquired.path == candidatePath.string(),
                 "conversion fault did not reach the deterministic collision suffix");
    std::ifstream preserved(sentinelPath, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(preserved)), {});
    ok &= expect(bytes == sentinel, "conversion cleanup changed the collision sentinel");
    std::size_t files = 0;
    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(directory)) ++files;
    ok &= expect(files == 1, "collision rejection left unexpected artifacts");
    return ok;
}

bool checkRecorderFailure(const std::filesystem::path& root) {
    const auto directory = root / "recorder";
    std::filesystem::create_directory(directory);
    const std::string path = directory.string();
    const std::string prefix = path + '/';
    mdojo::TrackingRecorder recorder;
    const auto before = descriptorCount();
    probe.directoryPrefix = prefix.c_str();
    const bool started = recorder.begin(path);
    const FailureObservation observation = observeFailure();
    bool ok = checkReleased(observation, before);
    ok &= expect(!started && recorder.recordingAttempted() && recorder.recordingFailed() &&
                     !recorder.recording() && recorder.framesWritten() == 0,
                 "recorder lost attempted conversion failure/resource state");
    ok &= expect(recorder.failureStage() == mdojo::RecordingFailureStage::Start &&
                     !recorder.end() && !recorder.end() &&
                     recorder.failureStage() == mdojo::RecordingFailureStage::Start,
                 "recorder lost first Start cause across repeated end");
    ok &= expect(!recorder.begin(path) && recorder.completedFilePath().empty() &&
                     recorder.completedSessionId() == 0,
                 "failed recorder restarted or published completed evidence");
    ok &= expect(std::filesystem::is_empty(directory), "failed recorder retained an artifact");
    return ok;
}

bool checkHealthyRecording(const std::filesystem::path& root) {
    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config config;
    config.outputDirectory = (root / "healthy").string();
    config.sessionIdOverride = 4343;
    if (!expect(writer.beginSession(config), "unarmed fdopen did not delegate")) return false;
    for (std::uint64_t i = 0; i < 2; ++i) {
        mdojo::TrackingFrame frame{};
        frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
        frame.frameIndex = i;
        frame.appTimeSeconds = static_cast<double>(i) * .02;
        frame.sourceTimestampNs = static_cast<std::int64_t>(i * 20'000'000);
        if (!expect(writer.pushFrame(frame), "healthy frame was rejected")) return false;
    }
    const std::string path = writer.filePath();
    if (!expect(writer.endSession() && !writer.failed(), "healthy finalization failed")) return false;
    const auto read = mdojo::readBinarySessionFrames(path);
    bool ok = expect(read.ok && !read.droppedTrailingChunk && read.frames.size() == 2 &&
                         read.identity.sessionId == 4343, "healthy real-reader round trip failed");
    if (read.frames.size() == 2) {
        for (std::uint64_t i = 0; i < 2; ++i) {
            const auto& frame = read.frames[i];
            ok &= expect(frame.frameIndex == i && frame.appTimeSeconds == static_cast<double>(i) * .02 &&
                             frame.sourceTimestampNs == static_cast<std::int64_t>(i * 20'000'000) &&
                             frame.sourceKind == static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber),
                         "healthy recording changed authored frame evidence");
        }
    }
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

extern "C" std::FILE* __real_fdopen(int, const char*);

extern "C" std::FILE* __wrap_fdopen(int fd, const char* mode) {
    if (probe.directoryPrefix && !probe.reached) {
        char link[64];
        char path[PATH_MAX];
        const int length = std::snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
        const ssize_t size = length > 0 && length < static_cast<int>(sizeof(link))
            ? readlink(link, path, sizeof(path) - 1) : -1;
        if (size >= 0 && size < static_cast<ssize_t>(sizeof(path) - 1)) {
            path[size] = '\0';
            const auto prefixLength = std::strlen(probe.directoryPrefix);
            if (std::strncmp(path, probe.directoryPrefix, prefixLength) == 0 &&
                std::strncmp(path + prefixLength, "session_", 8) == 0) {
                probe.reached = true;
                probe.fd = fd;
                std::memcpy(probe.path, path, static_cast<std::size_t>(size) + 1);
                struct stat named{};
                probe.actualEmptyFile = fstat(fd, &probe.identity) == 0 &&
                    stat(path, &named) == 0 && S_ISREG(probe.identity.st_mode) &&
                    probe.identity.st_size == 0 && probe.identity.st_dev == named.st_dev &&
                    probe.identity.st_ino == named.st_ino;
                errno = ENOMEM;
                return nullptr;
            }
        }
    }
    return __real_fdopen(fd, mode);
}

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::fprintf(stderr, "usage: recording_file_adoption_contract <owned-fixture-directory>\n");
        return 1;
    }
    std::filesystem::create_directories(argv[1]);
    std::string pattern = (std::filesystem::absolute(argv[1]) / "adoption-XXXXXX").string();
    if (!expect(mkdtemp(pattern.data()) != nullptr, "could not create owned fixture")) return 1;
    FixtureDirectory fixture{pattern};
    const auto before = descriptorCount();
    bool ok = checkWriterCollision(fixture.path);
    ok &= checkRecorderFailure(fixture.path);
    ok &= checkHealthyRecording(fixture.path);
    ok &= expect(descriptorCount() == before, "contract leaked a descriptor");
    if (ok) std::puts("recording_file_adoption_contract: OK");
    return ok ? 0 : 1;
} catch (const std::exception& error) {
    probe = {};
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
