// Linux/GNU-linker contract: post-start faults use the real recording stream.
// Fault injection and resource observation belong only to this executable.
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

enum class Fault { None, ChunkHeader, FramePayload, ChunkFooter, ChunkFlush };

struct Probe {
    std::FILE* file = nullptr;
    int fd = -1;
    bool startupFlushed = false;
    Fault fault = Fault::None;
    bool reached = false;
    bool partialBytesWritten = false;
};

Probe probe;

const char* faultName(Fault fault) {
    switch (fault) {
        case Fault::None: return "healthy";
        case Fault::ChunkHeader: return "chunk-header";
        case Fault::FramePayload: return "frame-payload";
        case Fault::ChunkFooter: return "chunk-footer";
        case Fault::ChunkFlush: return "chunk-flush";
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

mdojo::TrackingFrame makeFrame(std::uint64_t index, double time) {
    mdojo::TrackingFrame frame{};
    frame.frameIndex = index;
    frame.appTimeSeconds = time;
    frame.sourceTimestampNs = static_cast<std::int64_t>(time * 1'000'000'000.0);
    frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    frame.rightControllerTracked = 1;
    frame.rightControllerPose.position[0] = static_cast<float>(index) * .1f;
    return frame;
}

bool checkCase(const std::filesystem::path& root, Fault fault,
               bool priorChunk, bool recorderCase) {
    const auto directory = root / faultName(fault) /
        (priorChunk ? "prior-chunk" : "first-chunk") /
        (recorderCase ? "recorder" : "writer");
    const std::string directoryText = directory.string();
    const auto descriptors = descriptorCount();
    bool ok = true;
    {
        mdojo::BinarySessionWriter writer;
        mdojo::TrackingRecorder recorder;
        mdojo::BinarySessionWriter::Config config;
        config.outputDirectory = directoryText;
        config.sessionIdOverride = 4242;
        config.maxFramesPerChunk = 2;  // Exercise count rollover for the raw writer.
        config.chunkIntervalSec = 100.0;
        probe = {};
        const bool started = recorderCase ? recorder.begin(directoryText)
                                          : writer.beginSession(config);
        if (!expect(started, "healthy recording startup failed")) return false;

        // Bind to the stream captured at its actual file-header write. Verify
        // its descriptor names this owned file after the real header flush.
        char descriptorPath[64];
        char filePath[PATH_MAX];
        const int length = std::snprintf(descriptorPath, sizeof(descriptorPath),
                                         "/proc/self/fd/%d", probe.fd);
        const ssize_t bytes = length > 0 && length < static_cast<int>(sizeof(descriptorPath))
            ? readlink(descriptorPath, filePath, sizeof(filePath) - 1) : -1;
        if (!expect(bytes > 0 && bytes < static_cast<ssize_t>(sizeof(filePath) - 1),
                    "could not identify the recording descriptor")) return false;
        filePath[bytes] = '\0';
        const std::string path = filePath;
        struct stat live{}, named{};
        if (!expect(probe.file && probe.startupFlushed &&
                        fstat(probe.fd, &live) == 0 && stat(path.c_str(), &named) == 0 &&
                        S_ISREG(live.st_mode) && live.st_size == sizeof(mdojo::SessionFileHeader) &&
                        live.st_dev == named.st_dev && live.st_ino == named.st_ino &&
                        std::filesystem::path(path).parent_path() == directory,
                    "probe did not bind the actual successfully started recording")) return false;

        // Recorder keeps its public defaults: two samples at the interval
        // boundary flush two frames. Writer uses the same evidence via cap=2.
        constexpr double interval = mdojo::BinarySessionWriter::kDefaultChunkIntervalSec;
        const std::array frames{makeFrame(0, 0.0), makeFrame(1, interval),
                                makeFrame(2, interval + .25), makeFrame(3, 2 * interval)};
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

        if (priorChunk) {
            if (!expect(append(frames[0]) && append(frames[1]) && written() == 2 &&
                            (recorderCase || writer.chunksWritten() == 1),
                        "baseline chunk was not committed before arming the fault")) return false;
        }
        const std::size_t first = priorChunk ? 2 : 0;
        const std::uint64_t committed = priorChunk ? 2 : 0;
        probe.fault = fault;  // Startup and any prior complete chunk stay uninjected.
        if (!expect(append(frames[first]), "first buffered sample was rejected")) return false;
        const bool accepted = append(frames[first + 1]);

        // Observe closure before a reader/iterator can reuse the descriptor.
        const Probe observed = probe;
        probe = {};
        errno = 0;
        const bool closed = fstat(observed.fd, &live) == -1 && errno == EBADF;
        ok &= expect(std::memcmp(original.data(), frames.data(), sizeof(frames)) == 0,
                     "recording mutated the supplied canonical frame bytes");

        if (fault == Fault::None) {
            ok &= expect(accepted && !observed.reached && end() && end(),
                         "healthy delegated recording did not finalize");
            ok &= expect(written() == committed + 2, "healthy committed frame count is wrong");
            if (recorderCase) {
                ok &= expect(recorder.completedFilePath() == path &&
                                 recorder.completedSessionId() != 0 &&
                                 recorder.failureStage() == mdojo::RecordingFailureStage::None,
                             "healthy recorder did not publish completed identity");
            }
        } else {
            ok &= expect(observed.reached && !accepted,
                         "selected post-start I/O fault did not reject the append");
            ok &= expect(fault == Fault::ChunkFlush || observed.partialBytesWritten,
                         "short write did not actually persist partial chunk bytes");
            ok &= expect(closed && descriptorCount() == descriptors,
                         "chunk I/O failure did not release the actual descriptor");
            ok &= expect(written() == committed, "failed chunk increased committed frames");
            if (recorderCase) {
                ok &= expect(recorder.recordingAttempted() && recorder.recordingFailed() &&
                                 !recorder.recording() &&
                                 recorder.failureStage() == mdojo::RecordingFailureStage::Append,
                             "recorder did not retain failed Append/resource state");
                recorder.observe(makeFrame(4, 3 * interval));
                ok &= expect(!end() && !end() && !recorder.begin(directoryText + "/retry") &&
                                 recorder.failureStage() == mdojo::RecordingFailureStage::Append &&
                                 recorder.completedFilePath().empty() &&
                                 recorder.completedSessionId() == 0 && written() == committed &&
                                 !std::filesystem::exists(directory / "retry"),
                             "recorder retry/finalization changed first cause or published identity");
            } else {
                ok &= expect(writer.failed() && !writer.isActive() &&
                                 writer.chunksWritten() == (priorChunk ? 1u : 0u) &&
                                 !writer.pushFrame(makeFrame(4, 3 * interval)) &&
                                 !end() && !end() && written() == committed,
                             "writer lost failed/inactive state or committed chunk accounting");
            }
        }

        // fclose may flush buffered data even after our reported fflush error.
        // Thus readable bytes must not be confused with a completed recorder.
        if (fault == Fault::None || fault == Fault::ChunkFlush || priorChunk) {
            const auto read = mdojo::readBinarySessionFrames(path);
            const bool truncated = fault != Fault::None && fault != Fault::ChunkFlush;
            const std::size_t expected = truncated ? committed : committed + 2;
            ok &= expect(read.ok && read.droppedTrailingChunk == truncated &&
                             read.frames.size() == expected && read.identity.sessionId != 0,
                         "healthy bytes or earlier CRC-verified prefix were not retained");
            for (std::size_t i = 0; i < read.frames.size() && i < frames.size(); ++i) {
                ok &= expect(std::memcmp(&read.frames[i], &frames[i], sizeof(frames[i])) == 0,
                             "reader changed independently authored frame evidence");
            }
        }
    }
    ok &= expect(descriptorCount() == descriptors, "case leaked a descriptor after destruction");
    std::printf("%s: %s / %s / %s\n", ok ? "PASS" : "FAIL", faultName(fault),
                priorChunk ? "prior-chunk" : "first-chunk", recorderCase ? "recorder" : "writer");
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

extern "C" std::size_t __wrap_fwrite(const void* data, std::size_t size,
                                    std::size_t count, std::FILE* file) {
    if (!probe.file && size == sizeof(mdojo::SessionFileHeader) && count == 1 &&
        std::memcmp(data, "MDOJOXR1", 8) == 0) {
        probe.file = file;
        probe.fd = fileno(file);
    }
    if (probe.file == file && !probe.reached) {
        const bool selected =
            (probe.fault == Fault::ChunkHeader && size == sizeof(mdojo::SessionChunkHeader) &&
             count == 1 && std::memcmp(data, "CHNK", 4) == 0) ||
            (probe.fault == Fault::FramePayload && size == sizeof(mdojo::TrackingFrame) && count == 2) ||
            (probe.fault == Fault::ChunkFooter && size == sizeof(mdojo::SessionChunkFooter) &&
             count == 1 && std::memcmp(data, "CHND", 4) == 0);
        if (selected) {
            probe.reached = true;
            // Write all but the last byte, including a partial element. Return
            // only complete elements, as fwrite does for a real short write.
            const std::size_t partial = size * count - 1;
            probe.partialBytesWritten = __real_fwrite(data, 1, partial, file) == partial;
            errno = ENOSPC;
            return count - 1;
        }
    }
    return __real_fwrite(data, size, count, file);
}

extern "C" int __wrap_fflush(std::FILE* file) {
    if (probe.file == file && probe.fault == Fault::ChunkFlush && !probe.reached) {
        probe.reached = true;
        errno = ENOSPC;
        return EOF;
    }
    const int result = __real_fflush(file);
    if (probe.file == file && !probe.startupFlushed && result == 0) probe.startupFlushed = true;
    return result;
}

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::fprintf(stderr, "usage: recording_chunk_io_contract <owned-fixture-directory>\n");
        return 1;
    }
    std::filesystem::create_directories(argv[1]);
    std::string pattern = (std::filesystem::absolute(argv[1]) / "chunk-io-XXXXXX").string();
    if (!expect(mkdtemp(pattern.data()) != nullptr, "could not create owned fixture")) return 1;
    FixtureDirectory fixture{pattern};
    const auto before = descriptorCount();
    bool ok = true;
    for (const bool recorderCase : {false, true}) {
        ok &= checkCase(fixture.path, Fault::None, false, recorderCase);
        for (const bool priorChunk : {false, true}) {
            for (const Fault fault : {Fault::ChunkHeader, Fault::FramePayload,
                                      Fault::ChunkFooter, Fault::ChunkFlush}) {
                ok &= checkCase(fixture.path, fault, priorChunk, recorderCase);
            }
        }
    }
    ok &= expect(descriptorCount() == before, "contract leaked a descriptor");
    if (ok) std::puts("recording_chunk_io_contract: OK");
    return ok ? 0 : 1;
} catch (const std::exception& error) {
    probe = {};
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
