// Linux/GNU-linker contract: valid bytes do not imply successful retirement.
// All wrappers delegate real IO; failures and observation stay executable-local.
#include <array>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "persistence/BinarySessionReader.h"
#include "tracking/TrackingRecorder.h"

namespace {

enum class Fault { None, FinalFlush, Sync, Close, PendingChunkFlush, AppendChunkFlush };

struct Probe {
    std::FILE* file = nullptr;
    int fd = -1;
    struct stat identity{};
    bool armed = false;
    Fault fault = Fault::None;
    bool reached = false;
    unsigned flushCalls = 0;
    unsigned syncCalls = 0;
    unsigned closeCalls = 0;
    bool realOperationsSucceeded = true;
    bool closedTarget = false;
};

Probe probe;

const char* faultName(Fault fault) {
    switch (fault) {
        case Fault::None: return "healthy";
        case Fault::FinalFlush: return "final-flush";
        case Fault::Sync: return "sync";
        case Fault::Close: return "close";
        case Fault::PendingChunkFlush: return "pending-chunk-flush";
        case Fault::AppendChunkFlush: return "append-cause-retained";
    }
    return "unknown";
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

mdojo::TrackingFrame makeFrame(std::uint64_t index) {
    mdojo::TrackingFrame frame{};
    frame.frameIndex = index;
    frame.appTimeSeconds = static_cast<double>(index) *
        mdojo::BinarySessionWriter::kDefaultChunkIntervalSec;
    frame.sourceTimestampNs = static_cast<std::int64_t>(frame.appTimeSeconds * 1'000'000'000.0);
    frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    frame.rightControllerTracked = 1;
    frame.rightControllerPose.position[0] = static_cast<float>(index) * .1f;
    return frame;
}

bool checkCase(const std::filesystem::path& root, Fault fault, bool recorderCase) {
    const auto directory = root / faultName(fault) / (recorderCase ? "recorder" : "writer");
    const std::string directoryText = directory.string();
    const auto descriptors = descriptorCount();
    bool ok = true;
    {
        mdojo::BinarySessionWriter writer;
        mdojo::TrackingRecorder recorder;
        mdojo::BinarySessionWriter::Config config;
        config.outputDirectory = directoryText;
        config.sessionIdOverride = 4242;
        config.maxFramesPerChunk = 2;
        config.chunkIntervalSec = 100.0;
        probe = {};
        const bool started = recorderCase ? recorder.begin(directoryText)
                                          : writer.beginSession(config);
        if (!expect(started && probe.file && probe.fd >= 0,
                    "real recording startup failed before fault arming")) return false;

        char descriptorPath[64];
        char filePath[PATH_MAX];
        const int length = std::snprintf(descriptorPath, sizeof(descriptorPath),
                                         "/proc/self/fd/%d", probe.fd);
        const ssize_t bytes = length > 0 && length < static_cast<int>(sizeof(descriptorPath))
            ? readlink(descriptorPath, filePath, sizeof(filePath) - 1) : -1;
        if (!expect(bytes > 0 && bytes < static_cast<ssize_t>(sizeof(filePath) - 1),
                    "could not identify recording stream")) return false;
        filePath[bytes] = '\0';
        const std::string path = filePath;
        struct stat named{};
        if (!expect(fstat(probe.fd, &probe.identity) == 0 && stat(path.c_str(), &named) == 0 &&
                        S_ISREG(named.st_mode) && named.st_size == sizeof(mdojo::SessionFileHeader) &&
                        named.st_dev == probe.identity.st_dev && named.st_ino == probe.identity.st_ino &&
                        std::filesystem::path(path).parent_path() == directory,
                    "fault target was not the actual flushed recording file")) return false;

        const std::array frames{makeFrame(0), makeFrame(1)};
        std::array<unsigned char, sizeof(frames)> original{};
        std::memcpy(original.data(), frames.data(), sizeof(frames));
        const auto append = [&](const mdojo::TrackingFrame& frame) {
            if (!recorderCase) return writer.pushFrame(frame);
            recorder.observe(frame);
            return !recorder.recordingFailed();
        };
        const auto written = [&] {
            return recorderCase ? recorder.framesWritten() : writer.framesWritten();
        };
        const auto end = [&] { return recorderCase ? recorder.end() : writer.endSession(); };
        const bool pending = fault == Fault::PendingChunkFlush;
        const bool appendFault = fault == Fault::AppendChunkFlush;
        if (!expect(append(frames[0]) && written() == 0,
                    "first sample was not buffered without committing a chunk")) return false;

        if (appendFault) {
            probe.armed = true;
            probe.fault = fault;
            ok &= expect(!append(frames[1]) &&
                             recorder.failureStage() == mdojo::RecordingFailureStage::Append,
                         "append control did not establish its first Append failure");
        } else if (!pending) {
            if (!expect(append(frames[1]) && written() == 2 &&
                            (recorderCase || writer.chunksWritten() == 1),
                        "final fault was armed before a complete chunk committed")) return false;
        }

        probe.armed = true;
        probe.fault = fault;
        const bool ended = end();
        // Observe closure immediately, before any reader can reuse the number.
        struct stat live{};
        errno = 0;
        const bool closed = fstat(probe.fd, &live) == -1 && errno == EBADF;
        const Probe firstEnd = probe;
        const bool endedAgain = end();
        ok &= expect(probe.flushCalls == firstEnd.flushCalls &&
                         probe.syncCalls == firstEnd.syncCalls &&
                         probe.closeCalls == firstEnd.closeCalls,
                     "repeated end performed native IO or closed the stream again");
        probe = {};

        const bool failed = fault != Fault::None;
        const bool chunkFailed = pending || appendFault;
        const std::uint64_t committed = chunkFailed ? 0 : 2;
        ok &= expect(ended == !failed && endedAgain == !failed,
                     "final operation result did not control persistent completion failure");
        ok &= expect(firstEnd.reached == failed && firstEnd.realOperationsSucceeded &&
                         firstEnd.flushCalls == 1 && firstEnd.closeCalls == 1 &&
                         firstEnd.syncCalls == (chunkFailed ? 0u : 1u),
                     "selected fault missed its real operation or bypassed remaining retirement");
        ok &= expect(closed && firstEnd.closedTarget && descriptorCount() == descriptors,
                     "finalization did not release the actual recording descriptor exactly once");
        ok &= expect(written() == committed,
                     "finalization failure changed successfully flushed frame accounting");
        ok &= expect(std::memcmp(original.data(), frames.data(), sizeof(frames)) == 0,
                     "finalization changed supplied canonical evidence");

        if (recorderCase) {
            const auto expectedStage = appendFault ? mdojo::RecordingFailureStage::Append :
                (failed ? mdojo::RecordingFailureStage::Finalize : mdojo::RecordingFailureStage::None);
            ok &= expect(!recorder.recording() && recorder.recordingAttempted() &&
                             recorder.recordingFailed() == failed &&
                             recorder.failureStage() == expectedStage,
                         "recorder lost the first failure stage or resource state");
            if (failed) {
                recorder.observe(makeFrame(2));
                ok &= expect(!recorder.end() && !recorder.begin(directoryText + "/retry") &&
                                 recorder.failureStage() == expectedStage &&
                                 recorder.completedFilePath().empty() &&
                                 recorder.completedSessionId() == 0 && written() == committed &&
                                 !std::filesystem::exists(directory / "retry"),
                             "failed recorder restarted or published completed identity");
            } else {
                ok &= expect(recorder.completedFilePath() == path &&
                                 recorder.completedSessionId() != 0,
                             "healthy recorder did not publish completed identity");
            }
        } else {
            ok &= expect(!writer.isActive() && writer.failed() == failed &&
                             writer.chunksWritten() == (chunkFailed ? 0u : 1u),
                         "writer lost failure/resource state or committed chunk accounting");
        }

        // The wrappers really close/flush the stream before reporting a final
        // error. Prove that parseable evidence still cannot publish completion.
        const auto read = mdojo::readBinarySessionFrames(path);
        const std::size_t readableFrames = pending ? 1 : 2;
        ok &= expect(read.ok && !read.droppedTrailingChunk &&
                         read.frames.size() == readableFrames && read.identity.sessionId != 0,
                     "real reader did not recover the independently valid recording bytes");
        for (std::size_t i = 0; i < read.frames.size() && i < frames.size(); ++i) {
            ok &= expect(std::memcmp(&read.frames[i], &frames[i], sizeof(frames[i])) == 0,
                         "readable recording changed authored frame bytes");
        }
    }
    ok &= expect(descriptorCount() == descriptors, "case leaked a descriptor after destruction");
    std::printf("%s: %s / %s\n", ok ? "PASS" : "FAIL", faultName(fault),
                recorderCase ? "recorder" : "writer");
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

extern "C" std::size_t __real_fwrite(const void*, std::size_t, std::size_t, std::FILE*);
extern "C" int __real_fflush(std::FILE*);
extern "C" int __real_fsync(int);
extern "C" int __real_fclose(std::FILE*);

extern "C" std::size_t __wrap_fwrite(const void* data, std::size_t size,
                                    std::size_t count, std::FILE* file) {
    if (!probe.file && size == sizeof(mdojo::SessionFileHeader) && count == 1 &&
        std::memcmp(data, "MDOJOXR1", 8) == 0) {
        probe.file = file;
        probe.fd = fileno(file);
    }
    return __real_fwrite(data, size, count, file);
}

extern "C" int __wrap_fflush(std::FILE* file) {
    const bool target = probe.armed && file == probe.file;
    if (target) ++probe.flushCalls;
    const int result = __real_fflush(file);
    if (target) {
        probe.realOperationsSucceeded &= result == 0;
        if (!probe.reached && (probe.fault == Fault::FinalFlush ||
                              probe.fault == Fault::PendingChunkFlush ||
                              probe.fault == Fault::AppendChunkFlush)) {
            probe.reached = true;
            errno = EIO;
            return EOF;
        }
    }
    return result;
}

extern "C" int __wrap_fsync(int fd) {
    const bool target = probe.armed && fd == probe.fd;
    if (target) ++probe.syncCalls;
    const int result = __real_fsync(fd);
    if (target) {
        probe.realOperationsSucceeded &= result == 0;
        if (!probe.reached && probe.fault == Fault::Sync) {
            probe.reached = true;
            errno = EIO;
            return -1;
        }
    }
    return result;
}

extern "C" int __wrap_fclose(std::FILE* file) {
    const bool target = probe.armed && file == probe.file;
    if (target) {
        ++probe.closeCalls;
        struct stat live{};
        probe.closedTarget = fileno(file) == probe.fd && fstat(probe.fd, &live) == 0 &&
            live.st_dev == probe.identity.st_dev && live.st_ino == probe.identity.st_ino;
    }
    // A reported fclose failure must still relinquish the stream. Do not fake
    // a leak, or access FILE after the actual libc close has returned.
    const int result = __real_fclose(file);
    if (target) {
        probe.realOperationsSucceeded &= result == 0;
        if (!probe.reached && probe.fault == Fault::Close) {
            probe.reached = true;
            errno = EIO;
            return EOF;
        }
    }
    return result;
}

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::fprintf(stderr, "usage: recording_final_io_contract <owned-fixture-directory>\n");
        return 1;
    }
    std::filesystem::create_directories(argv[1]);
    std::string pattern = (std::filesystem::absolute(argv[1]) / "final-io-XXXXXX").string();
    if (!expect(mkdtemp(pattern.data()) != nullptr, "could not create owned fixture")) return 1;
    FixtureDirectory fixture{pattern};
    const auto before = descriptorCount();
    bool ok = true;
    for (const bool recorderCase : {false, true}) {
        for (const Fault fault : {Fault::None, Fault::FinalFlush, Fault::Sync,
                                  Fault::Close, Fault::PendingChunkFlush}) {
            ok &= checkCase(fixture.path, fault, recorderCase);
        }
    }
    ok &= checkCase(fixture.path, Fault::AppendChunkFlush, true);
    ok &= expect(descriptorCount() == before, "contract leaked a descriptor");
    if (ok) std::puts("recording_final_io_contract: OK");
    return ok ? 0 : 1;
} catch (const std::exception& error) {
    probe = {};
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
