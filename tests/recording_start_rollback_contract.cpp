#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <string>

#include "tracking/TrackingRecorder.h"

namespace {

enum class Fault { HeaderWrite, HeaderFlush, Reserve };

struct Probe {
    bool armed = false;
    Fault fault = Fault::HeaderWrite;
    bool failCleanup = false;
    bool primaryReached = false;
    bool cleanupPending = false;
    bool cleanupReached = false;
    bool failedBeforeCleanup = false;
    std::FILE* file = nullptr;
    const mdojo::BinarySessionWriter* writer = nullptr;
};

Probe probe;

void* allocate(std::size_t bytes) {
    // Each case uses a fresh writer. Target its bounded frame-buffer allocation,
    // not an allocation ordinal or a header flush that must now happen later.
    constexpr std::size_t reserveBytes =
        mdojo::BinarySessionWriter::kDefaultMaxFramesPerChunk * sizeof(mdojo::TrackingFrame);
    if (probe.armed && probe.fault == Fault::Reserve && !probe.primaryReached &&
        bytes == reserveBytes) {
        probe.primaryReached = true;
        throw std::bad_alloc{};
    }
    if (probe.cleanupPending) {
        probe.cleanupPending = false;  // Unwinding and assertions may allocate.
        probe.cleanupReached = true;
        probe.failedBeforeCleanup = probe.writer && probe.writer->failed() &&
            !probe.writer->isActive();
        throw std::bad_alloc{};
    }
    if (void* memory = std::malloc(bytes == 0 ? 1 : bytes)) return memory;
    throw std::bad_alloc{};
}

const char* faultName(Fault fault) {
    switch (fault) {
        case Fault::HeaderWrite: return "header-write";
        case Fault::HeaderFlush: return "header-flush";
        case Fault::Reserve: return "reserve";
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

void arm(Fault fault, bool failCleanup, const mdojo::BinarySessionWriter* writer = nullptr) {
    probe = {};
    probe.armed = true;
    probe.fault = fault;
    probe.failCleanup = failCleanup;
    probe.writer = writer;
}

bool checkFault(const std::filesystem::path& root, Fault fault, bool failCleanup, bool recorderCase) {
    const bool reserveFault = fault == Fault::Reserve;
    const char* phase = reserveFault ? "before-filesystem" :
        (failCleanup ? "cleanup-fault" : "ordinary-cleanup");
    const auto directory = root / faultName(fault) /
        phase /
        (recorderCase ? "recorder" : "writer");
    // Cleanup-fault cases intentionally leave orphans; each rerun owns a fresh case.
    std::filesystem::remove_all(directory);
    const std::string path = directory.string();  // Prepare before fault arming.
    const auto descriptors = descriptorCount();
    bool ok = true;
    bool escaped = false;
    bool started = true;
    Probe result;
    if (recorderCase) {
        mdojo::TrackingRecorder recorder;
        arm(fault, failCleanup);
        try { started = recorder.begin(path); }
        catch (...) { escaped = true; }
        result = probe;
        probe = {};
        ok &= expect(!escaped && !started, "recorder startup escaped or succeeded");
        ok &= expect(recorder.recordingAttempted() && recorder.recordingFailed() &&
                         !recorder.recording(), "recorder lost attempted failure/resource state");
        ok &= expect(recorder.failureStage() == mdojo::RecordingFailureStage::Start &&
                         !recorder.end() && !recorder.end() &&
                         recorder.failureStage() == mdojo::RecordingFailureStage::Start,
                     "cleanup lost first Start failure");
        ok &= expect(recorder.completedFilePath().empty() && recorder.completedSessionId() == 0,
                     "failed startup published completed identity");
        ok &= expect(recorder.framesWritten() == 0, "failed startup recorded frames");
        ok &= expect(!recorder.begin(path), "failed recorder startup permitted restart");
    } else {
        mdojo::BinarySessionWriter writer;
        mdojo::BinarySessionWriter::Config config;
        config.outputDirectory = path;
        arm(fault, failCleanup, &writer);
        try { started = writer.beginSession(config); }
        catch (...) { escaped = true; }
        result = probe;
        probe = {};
        ok &= expect(!escaped && !started, "writer startup escaped or succeeded");
        ok &= expect(writer.failed() && !writer.isActive() &&
                         !writer.endSession() && !writer.endSession(),
                     "writer rollback lost persistent failure or released-resource state");
        ok &= expect(writer.filePath().empty(), "writer rollback retained a usable path");
        ok &= expect(writer.sessionId() == 0 && writer.framesWritten() == 0 &&
                         writer.chunksWritten() == 0,
                     "failed startup published identity or written-frame counters");
        if (failCleanup) {
            ok &= expect(result.failedBeforeCleanup, "writer was not failed/inactive before cleanup");
        }
    }
    ok &= expect(result.primaryReached, "selected startup fault was not reached");
    ok &= expect(result.cleanupReached == failCleanup, "cleanup fault reachability mismatch");
    ok &= expect(descriptorCount() == descriptors, "startup rollback leaked a descriptor");
    if (reserveFault) {
        ok &= expect(result.file == nullptr, "reserve failure reached session header IO");
        ok &= expect(!std::filesystem::exists(directory),
                     "reserve failure mutated the session filesystem");
    } else {
        ok &= expect(result.file != nullptr,
                     "header fault was not reached after actual file acquisition");
        std::size_t artifacts = 0;
        for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(directory)) {
            ++artifacts;
        }
        ok &= expect(artifacts == (failCleanup ? 1u : 0u),
                     "ordinary rollback did not remove its artifact or cleanup fault missed removal");
    }
    std::printf("%s: %s / %s / %s\n", ok ? "PASS" : "FAIL", faultName(fault),
                phase,
                recorderCase ? "recorder" : "writer");
    return ok;
}

}  // namespace

// Linux/GNU-linker test seam only. Header write/flush still use a real FILE;
// every unrelated stdio call delegates unchanged to libc.
extern "C" std::size_t __real_fwrite(const void*, std::size_t, std::size_t, std::FILE*);
extern "C" int __real_fflush(std::FILE*);

extern "C" std::size_t __wrap_fwrite(const void* data, std::size_t size,
                                     std::size_t count, std::FILE* file) {
    if (probe.armed && !probe.file && size == sizeof(mdojo::SessionFileHeader) && count == 1) {
        probe.file = file;
        if (probe.fault == Fault::HeaderWrite) {
            probe.primaryReached = true;
            probe.cleanupPending = probe.failCleanup;
            errno = EIO;
            return 0;
        }
    }
    return __real_fwrite(data, size, count, file);
}

extern "C" int __wrap_fflush(std::FILE* file) {
    if (probe.armed && probe.file == file && !probe.primaryReached &&
        probe.fault == Fault::HeaderFlush) {
        probe.primaryReached = true;
        probe.cleanupPending = probe.failCleanup;
        errno = EIO;
        return EOF;
    }
    return __real_fflush(file);
}

void* operator new(std::size_t bytes) { return allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocate(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::fprintf(stderr, "usage: recording_start_rollback_contract <owned-fixture-directory>\n");
        return 1;
    }
    const auto root = std::filesystem::path(argv[1]) / std::string(64, 'r');
    std::filesystem::create_directories(root);
    bool ok = true;
    for (const bool recorderCase : {false, true}) {
        ok &= checkFault(root, Fault::Reserve, false, recorderCase);
    }
    for (const Fault fault : {Fault::HeaderWrite, Fault::HeaderFlush}) {
        for (const bool cleanupFault : {false, true}) {
            for (const bool recorderCase : {false, true}) {
                ok &= checkFault(root, fault, cleanupFault, recorderCase);
            }
        }
    }
    return ok ? 0 : 1;
} catch (const std::exception& error) {
    probe = {};
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
