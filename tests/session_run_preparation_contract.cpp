// Shared startup integration, using real IO owners without a renderer/XR runtime.
// A FIFO serves exact career bytes and observes reads; no production test hook.
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <variant>
#include <vector>

#include "app/SessionRunPreparation.h"
#include "persistence/BinarySessionReader.h"
#include "support/ReplayClockFixtures.h"

namespace {
namespace fs = std::filesystem;
using namespace mdojo;

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class FixtureRoot {
public:
    explicit FixtureRoot(const fs::path& parent) {
        fs::create_directories(parent);
        std::string pattern = (parent / "run-XXXXXX").string();
        char* result = ::mkdtemp(pattern.data());
        if (!result) throw std::runtime_error("cannot create private fixture root");
        path = result;
    }
    ~FixtureRoot() { std::error_code error; fs::remove_all(path, error); }
    FixtureRoot(const FixtureRoot&) = delete;
    FixtureRoot& operator=(const FixtureRoot&) = delete;
    fs::path path;
};

class CareerAccess {
public:
    explicit CareerAccess(const fs::path& path)
        : m_path(path), m_bytes(replay_clock_fixture::bytes(path)) {
        // Unlike atime/inotify, reader acquisition works on noatime mounts
        // without consuming the host user's limited notification instances.
        expect(m_bytes.size() <= 4096, "career fixture exceeds atomic FIFO payload");
        fs::remove(m_path);
        if (::mkfifo(m_path.c_str(), 0600) != 0) {
            restore();
            throw std::runtime_error("cannot create career FIFO fixture");
        }
        try { m_feeder = std::thread([this] { feed(); }); }
        catch (...) { restore(); throw; }
    }
    ~CareerAccess() { stop(); restore(); }
    CareerAccess(const CareerAccess&) = delete;
    CareerAccess& operator=(const CareerAccess&) = delete;

    void expectAccess(bool expected) {
        stop();
        expect(m_ok, "career FIFO feeder failed");
        expect(m_observed == expected, expected ? "accepted preparation did not read career"
                                               : "rejected preparation accessed career");
        restore(); // Restore the regular file before byte/directory comparisons.
    }
private:
    void feed() noexcept {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!m_stop.load() && std::chrono::steady_clock::now() < deadline) {
            const int fd = ::open(m_path.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd >= 0) {
                m_observed = true;
                ssize_t count;
                do { count = ::write(fd, m_bytes.data(), m_bytes.size()); }
                while (count < 0 && errno == EINTR);
                m_ok = count == static_cast<ssize_t>(m_bytes.size());
                ::close(fd); // EOF lets the actual career reader finish normally.
                return;
            }
            if (errno != ENXIO && errno != EINTR) { m_ok = false; return; }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    void stop() noexcept {
        m_stop.store(true);
        if (m_feeder.joinable()) m_feeder.join();
    }
    void restore() noexcept {
        if (m_restored) return;
        std::error_code error;
        fs::remove(m_path, error);
        std::ofstream stream(m_path, std::ios::binary);
        stream << m_bytes;
        m_restored = true;
    }
    fs::path m_path;
    std::string m_bytes;
    std::atomic<bool> m_stop = false;
    std::thread m_feeder;
    bool m_observed = false;
    bool m_ok = true;
    bool m_restored = false;
};

class BorrowedSource final : public XRTrackingSource {
public:
    OpenXRSampleResult sample(XRSample&) override {
        ++samples;
        return {OpenXRSampleStatus::TemporarilyUnavailable};
    }
    std::uint64_t continuityGeneration() const noexcept override {
        ++generationReads;
        return 0;
    }
    unsigned samples = 0;
    mutable unsigned generationReads = 0;
};

using Files = std::map<std::string, std::string>;
Files files(const fs::path& root) {
    Files result;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) {
            result.emplace(entry.path().lexically_relative(root).string(),
                           replay_clock_fixture::bytes(entry.path()));
        }
    }
    return result;
}

AppOptions options(const fs::path& directory, RecordingPolicy policy) {
    AppOptions value;
    value.sessionDir = directory.string();
    value.recordingPolicy = policy;
    value.wellness = true;
    value.wellnessCycles = 2;
    value.maxFrames = 17;
    value.sessionSeconds = 9;
    value.screenshotPath = (directory / "requested.ppm").string();
    value.screenshotFrame = 7;
    return value;
}

fs::path career(const fs::path& directory) {
    fs::create_directories(directory);
    CareerProfile profile;
    profile.sessionsPlayed = 4;
    profile.movementDerivationRevision = kMovementDerivationRevision;
    profile.focusEstablished = true;
    profile.lastFocus = static_cast<std::uint8_t>(SessionGrade::Focus::ReachCoverage);
    profile.focusIntensity01 = .75f;
    const fs::path path = directory / "career.json";
    expect(writeCareerProfile(path.string(), profile), "cannot write valid career fixture");
    return path;
}

void noPublishedPlan(const SessionRunPreparation& prepared) {
    expect(prepared.career.sessionsPlayed == 0 && !prepared.career.focusEstablished,
           "rejected startup published career state");
    expect(prepared.plan.mode == GameMode::Basic && !prepared.plan.objective.active() &&
           prepared.plan.termination.maxFrames == 0 && prepared.plan.focusPlan.directive.empty(),
           "rejected startup published a resolved run plan");
}

void acceptedPlan(const SessionRunPreparation& prepared, bool replay) {
    expect(prepared.ready(), "accepted startup was rejected");
    expect(prepared.career.sessionsPlayed == 4 && prepared.plan.focusPlan.hasConfirmedFocus &&
           prepared.plan.focusPlan.state == FocusPlanState::Confirmed,
           "accepted startup lost career provenance");
    expect(prepared.plan.mode == GameMode::Wellness &&
           prepared.plan.gameSystem.mode == GameMode::Wellness &&
           prepared.plan.objective.kind == RunObjectiveKind::WellnessCycles &&
           prepared.plan.objective.goal == 2 && prepared.plan.gameSystem.wellnessCycles == 2 &&
           prepared.plan.termination.maxFrames == 17 && prepared.plan.termination.sessionSeconds == 9,
           "accepted startup lost resolved mode/objective/termination");
    expect(prepared.plan.replayRun == replay && prepared.plan.interpretationKind ==
           (replay ? SessionInterpretationKind::CurrentRuntimeReinterpretation
                   : SessionInterpretationKind::OriginatingEvaluation),
           "startup interpretation authority mismatch");
    const SessionTuning& tuning = prepared.plan.gameSystem.tuning;
    expect(tuning.reachEmphasis == (replay ? 0.0f : .75f) &&
           tuning.symmetryEmphasis == 0.0f && tuning.smoothnessEmphasis == 0.0f,
           "replay was biased by current career, or originating tuning was lost");
    expect(prepared.evidence.screenshot.targetFrame == 7,
           "accepted startup lost immutable capture intent");
}

constexpr std::array policies = {RecordingPolicy::Disabled, RecordingPolicy::BestEffort,
                                RecordingPolicy::Required};

void rejectedReplay(const fs::path& root, const std::string& validPath) {
    const fs::path corrupt = root / "corrupt.mdojoxr";
    { std::ofstream stream(corrupt); stream << "not a recording"; }
    for (unsigned kind = 0; kind < 4; ++kind) {
        for (RecordingPolicy policy : policies) {
            const auto directory = root / ("rejected-" + std::to_string(kind) + "-" +
                                          std::to_string(static_cast<int>(policy)));
            const auto profile = career(directory);
            AppOptions request = options(directory, policy);
            request.replayPath = kind == 0 ? (root / "missing.mdojoxr").string()
                               : kind == 1 ? corrupt.string() : validPath;
            request.screenshotFrame = -7;
            BorrowedSource source;
            TrackingPipelineConfig config;
            config.replayPath = request.replayPath;
            config.enableXR = config.basicGame = true;
            config.borrowedXRSource = &source;
            if (kind == 2) config.replayMaxRecordingBytes = 0;
            if (kind == 3) config.replayMaxDecodedFrameBytes = 0;
            TrackingPipeline pipeline(config);
            const auto before = files(root);
            CareerAccess access(profile);
            const auto prepared = prepareSessionRun(request, pipeline);
            expect(!prepared.ready() && prepared.failure ==
                   SessionRunPreparationFailure::RequestedReplayUnavailable,
                   "rejected replay did not win startup admission");
            expect(!prepared.recording.attempted && !pipeline.recording() &&
                   !pipeline.recordingFailed(), "rejected replay attempted originating recording");
            expect(source.samples == 0 && source.generationReads == 0 &&
                   pipeline.startupSource() == TrackingStartupSource::Replay,
                   "rejected replay touched a fallback source");
            expect(prepared.evidence.sessionDir == request.sessionDir &&
                   prepared.evidence.screenshot.path == request.screenshotPath &&
                   prepared.evidence.screenshot.targetFrame == 0,
                   "early rejection lost normalized evidence intent");
            access.expectAccess(false);
            noPublishedPlan(prepared);
            expect(pipeline.shutdown().status == RecordingFinalizationStatus::NotAttempted,
                   "rejected startup left a recording receipt");
            expect(files(root) == before, "rejected replay changed input/artifact files");
        }
    }
    std::puts("rejected replay: 12 policy/input cases passed");
}

void writerFailure(const fs::path& root) {
    for (RecordingPolicy policy : policies) {
        const fs::path blocked = root / ("blocked-" + std::to_string(static_cast<int>(policy)));
        { std::ofstream stream(blocked); stream << "regular file blocks recording directory"; }
        const auto before = files(root);
        AppOptions request = options(blocked, policy);
        TrackingPipeline pipeline;
        const auto prepared = prepareSessionRun(request, pipeline);
        expect(prepared.recording.attempted == recordingEnabled(policy) &&
               !prepared.recording.started, "writer failure admission facts mismatch");
        if (policy == RecordingPolicy::Required) {
            expect(!prepared.ready() && prepared.failure ==
                   SessionRunPreparationFailure::RequiredRecordingUnavailable,
                   "required recorder failure admitted a session");
            noPublishedPlan(prepared);
        } else {
            expect(prepared.ready(), "optional/disabled writer failure blocked the run");
            const auto capture = pipeline.capture(0.0);
            const auto* sample = std::get_if<TrackingPipeline::TrackingSample>(&capture);
            expect(sample && sample->frame.frameIndex == 0,
                   "recorder failure changed canonical source admission");
        }
        const auto& receipt = pipeline.shutdown();
        expect(receipt.status == (recordingEnabled(policy) ? RecordingFinalizationStatus::Failed
                                                           : RecordingFinalizationStatus::NotAttempted),
               "writer failure finalization facts mismatch");
        expect(files(root) == before, "failed writer created or changed an artifact");
    }
    std::puts("writer failure: required/best-effort/disabled cases passed");
}

void lateAdmission(const fs::path& root) {
    const fs::path directory = root / "late-admission";
    const auto profile = career(directory);
    AppOptions request = options(directory, RecordingPolicy::Required);
    BorrowedSource source;
    TrackingPipelineConfig config;
    config.enableXR = true;
    config.borrowedXRSource = &source;
    TrackingPipeline pipeline(config);
    expect(std::holds_alternative<TrackingPipeline::TrackingSample>(pipeline.capture(0.0)),
           "late-admission control did not capture a frame");
    const unsigned generations = source.generationReads;
    const auto before = files(root);
    CareerAccess access(profile);
    const auto prepared = prepareSessionRun(request, pipeline);
    expect(!prepared.ready() && prepared.failure ==
           SessionRunPreparationFailure::RequiredRecordingUnavailable &&
           prepared.recording.status == TrackingPipeline::RecordingStartStatus::CaptureAlreadyStarted,
           "late required recorder admission was not refused");
    expect(source.samples == 1 && source.generationReads == generations,
           "preparation sampled input after an admission failure");
    access.expectAccess(false);
    noPublishedPlan(prepared);
    expect(pipeline.shutdown().status == RecordingFinalizationStatus::NotAttempted,
           "late start refusal touched recorder IO");
    expect(files(root) == before, "late admission changed career/artifacts");
    std::puts("late required admission: no career read or extra capture");
}

void originating(const fs::path& root) {
    for (RecordingPolicy policy : policies) {
        const auto directory = root / ("originating-" + std::to_string(static_cast<int>(policy)));
        const auto profile = career(directory);
        const std::string originalCareer = replay_clock_fixture::bytes(profile);
        const AppOptions request = options(directory, policy);
        BorrowedSource source;
        TrackingPipelineConfig config;
        config.enableXR = true;
        config.borrowedXRSource = &source;
        TrackingPipeline pipeline(config);
        const auto generations = source.generationReads;
        CareerAccess access(profile);
        const auto prepared = prepareSessionRun(request, pipeline);
        acceptedPlan(prepared, false);
        access.expectAccess(true); // Positive control proves the observer is live.
        expect(source.samples == 0 && source.generationReads == generations,
               "successful preparation captured input");
        expect(prepared.recording.started == recordingEnabled(policy) &&
               prepared.plan.termination.recordingRequired == recordingRequired(policy),
               "originating recorder policy was not retained");
        const auto capture = pipeline.capture(0.0);
        const auto* sample = std::get_if<TrackingPipeline::TrackingSample>(&capture);
        expect(sample && sample->frame.frameIndex == 0 && source.samples == 1,
               "preparation consumed the first originating sample");
        const auto& receipt = pipeline.shutdown();
        if (recordingEnabled(policy)) {
            expect(receipt.completed() && receipt.framesWritten == 1,
                   "originating recording did not contain exactly the explicit capture");
            const auto binary = readBinarySessionFrames(std::string(receipt.completedPath));
            expect(binary.ok && binary.frames.size() == 1 && binary.frames[0].frameIndex == 0,
                   "originating startup produced invalid binary evidence");
        } else {
            expect(receipt.status == RecordingFinalizationStatus::NotAttempted,
                   "disabled recording created an originating receipt");
        }
        expect(replay_clock_fixture::bytes(profile) == originalCareer,
               "startup rewrote the rolling career");
    }
    std::puts("originating startup: three policies, career read and first-frame controls passed");
}

void replay(const fs::path& root, const std::string& validPath) {
    for (RecordingPolicy policy : policies) {
        const auto directory = root / ("replay-" + std::to_string(static_cast<int>(policy)));
        const auto profile = career(directory);
        AppOptions request = options(directory, policy);
        request.replayPath = validPath;
        BorrowedSource source;
        TrackingPipelineConfig config;
        config.replayPath = validPath;
        config.enableXR = true;
        config.borrowedXRSource = &source;
        TrackingPipeline pipeline(config);
        const auto before = files(root);
        CareerAccess access(profile);
        const auto prepared = prepareSessionRun(request, pipeline);
        const bool required = recordingRequired(policy);
        access.expectAccess(!required);
        if (required) {
            expect(!prepared.ready() && prepared.failure ==
                   SessionRunPreparationFailure::RequiredRecordingUnavailable &&
                   prepared.recording.status == TrackingPipeline::RecordingStartStatus::ReplayReadOnly,
                   "explicit required recording weakened read-only replay policy");
            noPublishedPlan(prepared);
        } else {
            acceptedPlan(prepared, true);
            expect(prepared.plan.replayIdentity.sessionId == pipeline.replayIdentity().sessionId &&
                   prepared.plan.replayIdentity.sessionId != 0,
                   "startup lost verified replay identity");
            const auto capture = pipeline.capture(999.0);
            const auto* sample = std::get_if<TrackingPipeline::TrackingSample>(&capture);
            expect(sample && replay_clock_fixture::retainsSource(sample->frame, 0, 1.0),
                   "preparation advanced or rewrote the first replay frame");
        }
        expect(source.samples == 0 && source.generationReads == 0,
               "replay preparation/capture touched live input");
        expect(pipeline.shutdown().status == RecordingFinalizationStatus::NotAttempted,
               "replay started an originating writer");
        expect(files(root) == before, "replay preparation rewrote origin/career/artifacts");
    }
    std::puts("replay startup: read-only identity/neutral tuning and required-policy refusal passed");
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) throw std::runtime_error("provide a project-local fixture parent");
    std::signal(SIGPIPE, SIG_IGN); // An unexpected early FIFO close becomes a test failure.
    FixtureRoot root(argv[1]);
    const std::string validPath = replay_clock_fixture::write(root.path / "source", {1.0, 1.02});
    expect(!validPath.empty(), "cannot create real replay fixture");
    rejectedReplay(root.path, validPath);
    writerFailure(root.path);
    lateAdmission(root.path);
    originating(root.path);
    replay(root.path, validPath);
    std::puts("session run preparation contract: 22 cases passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
}
