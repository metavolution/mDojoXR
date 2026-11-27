// Linux-only behavioral contract: inspect the real writer descriptor, then
// cross exec with an independently inheritable descriptor as a positive control.
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "persistence/BinarySessionReader.h"
#include "persistence/BinarySessionWriter.h"

extern char** environ;

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

struct OwnedDescriptor {
    int value = -1;
    ~OwnedDescriptor() { if (value >= 0) close(value); }
    OwnedDescriptor() = default;
    OwnedDescriptor(const OwnedDescriptor&) = delete;
    OwnedDescriptor& operator=(const OwnedDescriptor&) = delete;
};

struct OwnedChild {
    pid_t pid = -1;
    ~OwnedChild() {
        if (pid <= 0) return;
        kill(pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    }
    OwnedChild() = default;
    OwnedChild(const OwnedChild&) = delete;
    OwnedChild& operator=(const OwnedChild&) = delete;
};

struct FixtureDirectory {
    std::filesystem::path path;
    ~FixtureDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

bool sameFile(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

std::size_t descriptorCount() {
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& entry :
         std::filesystem::directory_iterator("/proc/self/fd")) ++count;
    return count;
}

int findRecordingDescriptor(const struct stat& recording) {
    int found = -1;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) {
        const std::string name = entry.path().filename().string();
        int fd = -1;
        const auto parsed = std::from_chars(name.data(), name.data() + name.size(), fd);
        if (parsed.ec != std::errc{} || parsed.ptr != name.data() + name.size()) continue;
        struct stat candidate{};
        if (fstat(fd, &candidate) == 0 && sameFile(candidate, recording)) {
            if (found >= 0) return -1; // Ambiguous ownership is a failure too.
            found = fd;
        }
    }
    return found;
}

bool parseNumber(std::string_view text, std::uintmax_t& value) {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

int execHelper(int argc, char** argv) {
    if (!expect(argc == 8, "invalid exec-helper arguments")) return 1;
    std::array<std::uintmax_t, 6> values{};
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (!expect(parseNumber(argv[i + 2], values[i]), "invalid descriptor identity")) return 1;
    }
    if (!expect(values[0] <= INT_MAX && values[3] <= INT_MAX,
                "descriptor number out of range")) return 1;
    struct stat marker{};
    if (!expect(fstat(static_cast<int>(values[3]), &marker) == 0 &&
                    static_cast<std::uintmax_t>(marker.st_dev) == values[4] &&
                    static_cast<std::uintmax_t>(marker.st_ino) == values[5],
                "inheritable positive control did not survive exec")) return 1;

    struct stat recording{};
    const int result = fstat(static_cast<int>(values[0]), &recording);
    const int error = errno;
    // The loader may reuse a closed descriptor number. Check identity, not only EBADF.
    if (!expect(result == 0 || error == EBADF, "unexpected recording fstat failure")) return 1;
    return expect(result != 0 ||
                      static_cast<std::uintmax_t>(recording.st_dev) != values[1] ||
                      static_cast<std::uintmax_t>(recording.st_ino) != values[2],
                  "recording descriptor survived exec") ? 0 : 1;
}

bool checkExecBoundary(int recordingFd, const struct stat& recording,
                       int markerFd, const struct stat& marker) {
    std::array<std::string, 8> text{
        "/proc/self/exe", "--exec-helper", std::to_string(recordingFd),
        std::to_string(static_cast<std::uintmax_t>(recording.st_dev)),
        std::to_string(static_cast<std::uintmax_t>(recording.st_ino)),
        std::to_string(markerFd),
        std::to_string(static_cast<std::uintmax_t>(marker.st_dev)),
        std::to_string(static_cast<std::uintmax_t>(marker.st_ino))};
    std::array<char*, 9> args{};
    for (std::size_t i = 0; i < text.size(); ++i) args[i] = text[i].data();
    OwnedChild child;
    const int spawned = posix_spawn(&child.pid, args[0], nullptr, nullptr, args.data(), environ);
    if (spawned != 0) {
        child.pid = -1;
        return expect(false, "could not exec contract helper");
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        int status = 0;
        const pid_t result = waitpid(child.pid, &status, WNOHANG);
        if (result == child.pid) {
            child.pid = -1;
            return expect(WIFEXITED(status) && WEXITSTATUS(status) == 0,
                          "exec helper failed its inheritance checks");
        }
        if (result < 0 && errno != EINTR) {
            if (errno == ECHILD) child.pid = -1;
            return expect(false, "could not reap exec helper");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return expect(false, "exec helper timed out"); // Owner kills/reaps on return.
}

bool checkRecording(const std::filesystem::path& directory) {
    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config config;
    config.outputDirectory = directory.string();
    config.sessionIdOverride = 4242;
    if (!expect(writer.beginSession(config), "writer startup failed")) return false;
    struct stat recording{};
    if (!expect(stat(writer.filePath().c_str(), &recording) == 0,
                "could not identify recording file")) return false;
    const int recordingFd = findRecordingDescriptor(recording);
    if (!expect(recordingFd >= 0, "expected exactly one recording descriptor")) return false;
    const int flags = fcntl(recordingFd, F_GETFD);
    bool ok = expect(flags >= 0 && (flags & FD_CLOEXEC) != 0,
                     "actual writer descriptor lacks FD_CLOEXEC");

    OwnedDescriptor markerFd;
    const auto markerPath = directory / "inheritable-marker";
    markerFd.value = open(markerPath.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    struct stat marker{};
    if (!expect(markerFd.value >= 0 && fstat(markerFd.value, &marker) == 0,
                "could not create inheritable positive control")) return false;
    const int markerFlags = fcntl(markerFd.value, F_GETFD);
    if (!expect(markerFlags >= 0 && (markerFlags & FD_CLOEXEC) == 0,
                "positive control is not inheritable")) return false;
    ok &= checkExecBoundary(recordingFd, recording, markerFd.value, marker);
    struct stat parent{};
    ok &= expect(fstat(recordingFd, &parent) == 0 && sameFile(parent, recording),
                 "exec affected the parent's recording descriptor");

    for (std::uint64_t i = 0; i < 2; ++i) {
        mdojo::TrackingFrame frame{};
        frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
        frame.frameIndex = i;
        frame.appTimeSeconds = static_cast<double>(i) * .02;
        frame.sourceTimestampNs = static_cast<std::int64_t>(i * 20'000'000);
        ok &= expect(writer.pushFrame(frame), "parent could not append after exec");
    }
    const std::string path = writer.filePath();
    ok &= expect(writer.endSession() && !writer.failed() && writer.framesWritten() == 2,
                 "parent could not finalize after exec");
    errno = 0;
    const int closed = fstat(recordingFd, &parent);
    ok &= expect(closed < 0 && errno == EBADF, "finalized writer retained its descriptor");
    const auto read = mdojo::readBinarySessionFrames(path);
    ok &= expect(read.ok && !read.droppedTrailingChunk && read.frames.size() == 2 &&
                     read.identity.sessionId == 4242,
                 "parent recording failed real-reader validation");
    if (read.frames.size() == 2) {
        for (std::uint64_t i = 0; i < 2; ++i) {
            const auto& frame = read.frames[i];
            ok &= expect(frame.frameIndex == i &&
                             frame.appTimeSeconds == static_cast<double>(i) * .02 &&
                             frame.sourceTimestampNs == static_cast<std::int64_t>(i * 20'000'000) &&
                             frame.sourceKind == static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber),
                         "parent recording changed authored frame evidence");
        }
    }
    return ok;
}

} // namespace

int main(int argc, char** argv) try {
    if (argc >= 2 && std::string_view(argv[1]) == "--exec-helper") return execHelper(argc, argv);
    if (argc != 2) {
        std::fprintf(stderr, "usage: recording_descriptor_contract <owned-fixture-directory>\n");
        return 1;
    }
    std::filesystem::create_directories(argv[1]);
    std::string pattern = (std::filesystem::path(argv[1]) / "descriptor-XXXXXX").string();
    if (!expect(mkdtemp(pattern.data()) != nullptr, "could not create owned fixture")) return 1;
    FixtureDirectory fixture{pattern};
    const auto before = descriptorCount();
    bool ok = checkRecording(fixture.path);
    ok &= expect(descriptorCount() == before, "parent leaked a recording/control descriptor");
    if (ok) std::puts("recording_descriptor_contract: OK");
    return ok ? 0 : 1;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
