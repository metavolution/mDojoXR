#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <new>
#include <string>
#include <variant>

#ifndef _WIN32
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "persistence/BinarySessionReader.h"
#include "tracking/TrackingPipeline.h"

namespace {

struct PublicationFailure final : std::bad_alloc {};
struct OuterFailure {};
const mdojo::TrackingPipeline* allocationTarget = nullptr;
bool injectionReached = false;

void* allocate(std::size_t bytes) {
    if (allocationTarget && !allocationTarget->recording()) {
        allocationTarget = nullptr;
        injectionReached = true;
        throw PublicationFailure{};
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

class BorrowedSource final : public mdojo::XRTrackingSource {
public:
    unsigned samples = 0;
    mdojo::OpenXRSampleResult sample(mdojo::XRSample&) override {
        ++samples;
        return {};  // Use the configured mock fallback; no native XR dependency.
    }
};

mdojo::TrackingPipelineConfig configFor(BorrowedSource& source) {
    mdojo::TrackingPipelineConfig config;
    config.enableXR = true;
    config.borrowedXRSource = &source;
    return config;
}

bool start(mdojo::TrackingPipeline& pipeline, const std::string& directory) {
    return expect(pipeline.beginRecording(directory).started(), "recording startup failed") &&
        expect(std::holds_alternative<mdojo::TrackingPipeline::TrackingSample>(pipeline.capture(0.0)),
               "initial canonical frame was not accepted");
}

bool checkExplicitFailure(const std::filesystem::path& root) {
    const auto directory = root / "explicit";
    std::filesystem::remove_all(directory);
    const auto descriptors = descriptorCount();
    BorrowedSource source;
    bool ok = true;
    {
        mdojo::TrackingPipeline pipeline(configFor(source));
        if (!start(pipeline, directory.string())) return false;
        const auto samples = source.samples;
        injectionReached = false;
        allocationTarget = &pipeline;
        bool originalException = false;
        try { pipeline.shutdown(); }
        catch (const PublicationFailure&) { originalException = true; }
        catch (...) { allocationTarget = nullptr; throw; }
        allocationTarget = nullptr;
        ok &= expect(injectionReached && originalException,
                     "explicit shutdown did not preserve the reached publication exception");
        ok &= expect(pipeline.recordingFailed() && !pipeline.recording() && !pipeline.xrLive(),
                     "failed shutdown did not retire recording/source state");
        const auto capture = pipeline.capture(.02);
        const auto* failure = std::get_if<mdojo::TrackingPipeline::TrackingFailure>(&capture);
        ok &= expect(failure && failure->reason ==
                         mdojo::TrackingPipeline::CaptureFailureReason::PipelineRetired &&
                         source.samples == samples,
                     "failed shutdown allowed capture or sampled the borrowed source");
        ok &= expect(pipeline.beginRecording(directory.string()).status ==
                         mdojo::TrackingPipeline::RecordingStartStatus::PipelineRetired,
                     "failed shutdown did not close recording admission");
        const auto& receipt = pipeline.shutdown();
        ok &= expect(receipt.failed() && receipt.failureStage ==
                         mdojo::RecordingFailureStage::Finalize && receipt.completedPath.empty() &&
                         receipt.completedSessionId == 0 && receipt.framesWritten == 0,
                     "failed shutdown lost its failure phase or published completed identity");
        ok &= expect(&receipt == &pipeline.shutdown() && receipt.failed(),
                     "repeated shutdown changed the failed receipt");
    }
    ok &= expect(descriptorCount() == descriptors, "failed shutdown leaked a descriptor");
    mdojo::XRSample sample;
    source.sample(sample);  // Borrowed object remains usable by its real owner.
    std::size_t artifacts = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        ++artifacts;
        const auto read = mdojo::readBinarySessionFrames(entry.path().string());
        ok &= expect(read.ok && !read.droppedTrailingChunk && read.frames.size() == 1 &&
                         read.frames.front().frameIndex == 0,
                     "failed receipt publication rewrote persisted canonical evidence");
    }
    return expect(artifacts == 1, "expected one retained originating recording") && ok;
}

bool checkDestructorFailure(const std::filesystem::path& root, bool unwinding) {
#ifndef _WIN32
    const std::string directory = (root / (unwinding ? "unwinding" : "destructor")).string();
    const pid_t child = fork();
    if (child < 0) return expect(false, "could not fork destructor probe");
    if (child == 0) {
        std::set_terminate([] { std::_Exit(86); });
        const auto descriptors = descriptorCount();
        BorrowedSource source;
        bool outerCaught = false;
        injectionReached = false;
        try {
            mdojo::TrackingPipeline pipeline(configFor(source));
            if (!start(pipeline, directory)) std::_Exit(2);
            allocationTarget = &pipeline;
            if (unwinding) throw OuterFailure{};
        } catch (const OuterFailure&) {
            outerCaught = true;
        } catch (...) { std::_Exit(3); }
        allocationTarget = nullptr;
        mdojo::XRSample sample;
        source.sample(sample);
        std::_Exit(injectionReached && outerCaught == unwinding && source.samples == 2 &&
                       descriptorCount() == descriptors ? 0 : 4);
    }
    int status = 0;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    return expect(waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
                  unwinding ? "pipeline destructor terminated during unwinding"
                            : "pipeline destructor terminated on finalization failure");
#else
    (void)root;
    (void)unwinding;
    std::fprintf(stderr, "SKIP: destructor subprocess probe requires POSIX\n");
    return true;
#endif
}

}  // namespace

void* operator new(std::size_t bytes) { return allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocate(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

int main(int argc, char** argv) try {
    if (argc != 2) return 1;
    const auto root = std::filesystem::path(argv[1]) / std::string(64, 'p');
    std::filesystem::create_directories(root);
    bool ok = checkExplicitFailure(root);
    ok &= checkDestructorFailure(root, false);
    ok &= checkDestructorFailure(root, true);
    if (!ok) return 1;
    std::printf("tracking shutdown failure contract ok (explicit retirement, destructor, unwinding)\n");
    return 0;
} catch (const std::exception& error) {
    allocationTarget = nullptr;
    std::fprintf(stderr, "FAIL: unexpected exception: %s\n", error.what());
    return 1;
}
