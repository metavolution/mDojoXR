// Shared app finalizer contract: real binary/session/artifact owners, no renderer.
// Its allocator replacement belongs only to this isolated Linux executable.
#include <array>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <nlohmann/json.hpp>

#include <sys/stat.h>
#include <unistd.h>

#include "app/SessionFinalization.h"
#include "app/ScreenshotCapture.h"
#include "persistence/BinarySessionReader.h"
#include "persistence/SessionOutcome.h"
#include "support/SessionFailureFixtures.h"

namespace {

using namespace mdojo;

enum class Mode { Healthy, ShutdownStandard, ShutdownOther, CopyStandard, CopyOther };

const char* modeName(Mode mode) {
    switch (mode) {
        case Mode::Healthy: return "healthy";
        case Mode::ShutdownStandard: return "shutdown-standard";
        case Mode::ShutdownOther: return "shutdown-other";
        case Mode::CopyStandard: return "copy-standard";
        case Mode::CopyOther: return "copy-other";
    }
    return "unknown";
}

bool copyMode(Mode mode) { return mode == Mode::CopyStandard || mode == Mode::CopyOther; }
bool otherMode(Mode mode) { return mode == Mode::ShutdownOther || mode == Mode::CopyOther; }

struct AllocationFailure final : std::bad_alloc {
    explicit AllocationFailure(bool copy) : copying(copy) {}
    const char* what() const noexcept override {
        return copying ? "finalizer receipt-copy probe" : "finalizer recording-publication probe";
    }
    bool copying;
};
struct OtherAllocationFailure {};

struct Probe {
    const TrackingPipeline* pipeline = nullptr;
    int descriptor = -1;
    std::size_t expectedBytes = 0;
    Mode mode = Mode::Healthy;
    bool armed = false;
    bool reached = false;
    bool closed = false;
    bool sizeMatched = false;
    bool healthy = false;
};
Probe probe;

void* allocate(std::size_t bytes) {
    if (probe.armed && !probe.pipeline->recording()) {
        // Observe the first post-close allocation, then disarm before throw,
        // diagnostic or unwind work. fstat independently checks native close.
        probe.armed = false;
        probe.reached = true;
        probe.sizeMatched = bytes == probe.expectedBytes;
        probe.healthy = !probe.pipeline->recordingFailed();
        struct stat status{};
        const int previousErrno = errno;
        errno = 0;
        probe.closed = fstat(probe.descriptor, &status) == -1 && errno == EBADF;
        errno = previousErrno;
        if (otherMode(probe.mode)) throw OtherAllocationFailure{};
        if (probe.mode != Mode::Healthy) throw AllocationFailure(copyMode(probe.mode));
    }
    if (void* memory = std::malloc(bytes == 0 ? 1 : bytes)) return memory;
    throw std::bad_alloc{};
}

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

std::string readText(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

bool field(const std::string& document, const char* key, const std::string& value) {
    return document.find(std::string("\"") + key + "\": \"" + value + "\"") != std::string::npos;
}

template <typename Number>
bool number(const std::string& document, const char* key, Number value) {
    return document.find(std::string("\"") + key + "\": " + std::to_string(value) + ",") !=
        std::string::npos;
}

std::size_t descriptorCount() {
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) ++count;
    return count;
}

int recordingDescriptor(const std::string& path) {
    struct stat named{};
    if (stat(path.c_str(), &named) != 0) return -1;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) {
        const std::string name = entry.path().filename().string();
        char* end = nullptr;
        const long value = std::strtol(name.c_str(), &end, 10);
        if (end == name.c_str() || *end != '\0' || value < 0 || value > INT_MAX) continue;
        struct stat live{};
        if (fstat(static_cast<int>(value), &live) == 0 && S_ISREG(live.st_mode) &&
            live.st_dev == named.st_dev && live.st_ino == named.st_ino) return static_cast<int>(value);
    }
    return -1;
}

class BorrowedSource final : public XRTrackingSource {
public:
    unsigned samples = 0;
    OpenXRSampleResult sample(XRSample&) override {
        ++samples;
        return {}; // Configured mock fallback; never a live XR claim.
    }
};

TrackingPipelineConfig configFor(BorrowedSource& source) {
    TrackingPipelineConfig config;
    config.enableXR = true;
    config.borrowedXRSource = &source;
    return config;
}

GraphicsQualityResolution fixtureQuality() {
    // Finalization receives resolved values; renderer quality admission is
    // outside this contract. Explicit graphics avoids the resolving default.
    return {.requested = "mobile-low", .effective = "basic", .graphics = ResolvedGraphicsQuality{}};
}

class ProbeGame final : public GameSystem {
public:
    unsigned ticks = 0;
    const Target* practiceTarget() const override { return nullptr; }
    HudModel hud() const override {
        HudModel result{};
        result.score = ticks;
        result.deflections = ticks;
        result.bestCombo = ticks;
        return result;
    }
    SessionSummary summary() const override {
        SessionSummary result{};
        std::strcpy(result.mode, "basic");
        result.deflections = ticks;
        result.bestCombo = ticks;
        return result;
    }
private:
    void tick(double, float, const TrackingFrame&) override { ++ticks; }
};

bool captureTwo(TrackingPipeline& pipeline, SessionRuntime& session, SessionRunResult& run,
                std::array<TrackingFrame, 2>& frames, bool flushed = false) {
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const double time = static_cast<double>(i) *
            (flushed ? BinarySessionWriter::kDefaultChunkIntervalSec : .02);
        auto capture = pipeline.capture(time);
        const auto* sample = std::get_if<TrackingPipeline::TrackingSample>(&capture);
        if (!expect(sample != nullptr, "fixture did not admit a canonical sample")) return false;
        frames[i] = sample->frame;
        (void)run.sourceContinuity.observe(sample->frame);
        (void)session.step(sample->simulationTimeSeconds, sample->frame);
    }
    return true;
}

bool sameFailure(const OperationalFailure& a, const OperationalFailure& b) {
    return a.stage == b.stage && a.resultKind == b.resultKind && a.result == b.result &&
        a.nativeStage == b.nativeStage && a.message == b.message && a.detail == b.detail &&
        a.textTruncated == b.textTruncated;
}

const std::array<const char*, 5> suffixes{
    ".combat.json", ".movement.json", ".achievements.json", ".context.json", ".outcome.json"};
const std::array<const char*, 5> rolling{
    "combat_last.json", "movement_last.json", "achievements_last.json", "context_last.json", "outcome_last.json"};

struct ReplayFixture { std::string recording; std::string sessionDir; };

bool checkRecorded(const std::filesystem::path& root, Mode mode, bool required,
                   bool earlierHostFailure, bool flushed, ReplayFixture& replayFixture) {
    const auto directory = root / modeName(mode) / (required ? "required" : "optional") /
        (earlierHostFailure ? "earlier" : "clean") / (flushed ? "flushed" : "buffered");
    const auto recordingDir = directory / "recordings" / std::string(80, 'p');
    SessionEvidencePlan evidence{.sessionDir = (directory / "review").string(), .screenshot = {}};
    std::filesystem::create_directories(evidence.sessionDir);
    CareerProfile prior;
    prior.sessionsPlayed = 7;
    prior.bestComboEver = 1;
    const std::string careerPath = evidence.sessionDir + "/career.json";
    if (!writeCareerProfile(careerPath, prior)) return false;
    const std::string careerBefore = readText(careerPath);
    const auto descriptors = descriptorCount();
    BorrowedSource source;
    {
        TrackingPipeline pipeline(configFor(source));
        if (!expect(pipeline.beginRecording(recordingDir.string()).started(), "recording admission failed"))
            return false;
        std::string rawPath;
        unsigned files = 0;
        for (const auto& entry : std::filesystem::directory_iterator(recordingDir)) {
            rawPath = entry.path().string();
            ++files;
        }
        const int descriptor = recordingDescriptor(rawPath);
        if (!expect(files == 1 && descriptor >= 0, "could not identify the real originating recording descriptor"))
            return false;
        auto game = std::make_unique<ProbeGame>();
        const auto* gameProbe = game.get();
        SessionRuntime session(std::move(game));
        SessionRunResult run(0);
        run.terminationReason = SessionTerminationReason::FrameLimit;
        if (earlierHostFailure) {
            run.failHost(OperationalFailureStage::TrackingCapture, "earlier host failure", "original detail",
                         OperationalResultKind::OpenXR, -17, 4);
        }
        const OperationalFailure first = run.firstOperationalFailure;
        const auto provisional = run.terminationReason;
        const auto quality = fixtureQuality();
        run.graphicsQuality = makeGraphicsQualityControlSnapshot(quality.graphics);
        SessionRunPlan plan;
        plan.recordingPolicy = required ? RecordingPolicy::Required : RecordingPolicy::BestEffort;
        plan.termination.recordingRequired = required;
        plan.termination.maxFrames = 2;
        std::array<TrackingFrame, 2> frames;
        if (!captureTwo(pipeline, session, run, frames, flushed)) return false;
        const auto sourceSamples = source.samples;
        const double sourceTime = session.sourceElapsedSeconds();
        if (copyMode(mode)) {
            const auto& receipt = pipeline.shutdown();
            if (!expect(receipt.completed() && receipt.framesWritten == 2,
                        "owning-copy probe did not start from a completed pipeline receipt")) return false;
        }

        std::printf("CASE %s %s %s %s\n", modeName(mode), required ? "required" : "optional",
                    earlierHostFailure ? "earlier" : "clean", flushed ? "flushed" : "buffered");
        std::fflush(stdout);
        probe = {.pipeline = &pipeline, .descriptor = descriptor, .expectedBytes = rawPath.size() + 1,
                 .mode = mode, .armed = true};
        int exit = -1;
        bool escaped = false;
        try {
            exit = finalizeSessionRun({evidence, plan, quality, pipeline, session, run});
        } catch (...) {
            escaped = true;
        }
        probe.armed = false;
        if (!expect(probe.reached && probe.closed && probe.sizeMatched && probe.healthy,
                    "finalizer injector missed the healthy post-close path allocation")) return false;
        if (!expect(!escaped, "recording exception escaped the shared finalizer")) return false;

        const bool failed = mode != Mode::Healthy;
        const bool incomplete = earlierHostFailure || (required && failed);
        if (!expect(exit == (failed || earlierHostFailure ? 1 : 0) && run.hostFailure == earlierHostFailure &&
                        run.terminationReason == provisional && session.completedSteps() == 2 &&
                        session.sourceElapsedSeconds() == sourceTime && gameProbe->ticks == 2 &&
                        source.samples == sourceSamples,
                    "finalization changed durable session facts, source sampling or exit policy")) return false;
        if (earlierHostFailure) {
            if (!expect(sameFailure(first, run.firstOperationalFailure), "recording failure replaced the first host cause"))
                return false;
        } else if (failed) {
            const auto& failure = run.firstOperationalFailure;
            const char* message = otherMode(mode) ? "unknown non-standard exception" :
                copyMode(mode) ? "finalizer receipt-copy probe" : "finalizer recording-publication probe";
            if (!expect(failure.stage == OperationalFailureStage::SessionFinalization &&
                            std::strcmp(failure.detail.data(), copyMode(mode) ? "receipt-copy" : "shutdown") == 0 &&
                            std::strcmp(failure.message.data(), message) == 0,
                        "shared finalizer lost recording exception stage/detail/text")) return false;
        } else if (!expect(!run.firstOperationalFailure.present(), "healthy finalization invented an operational failure")) {
            return false;
        }

        const auto read = readBinarySessionFrames(rawPath);
        if (!expect(read.ok && !read.droppedTrailingChunk && read.identity.sessionId != 0 &&
                        read.frames.size() == frames.size() &&
                        std::memcmp(read.frames.data(), frames.data(), frames.size() * sizeof(TrackingFrame)) == 0,
                    "finalization failure damaged or rewrote canonical recording evidence")) return false;
        const auto& receipt = pipeline.shutdown();
        const auto expectedStatus = failed && !copyMode(mode) ? RecordingFinalizationStatus::Failed
                                                             : RecordingFinalizationStatus::Completed;
        if (!expect(receipt.status == expectedStatus && !pipeline.recording() &&
                        pipeline.recordingFailed() == (failed && !copyMode(mode)),
                    "app-owned receipt failure changed raw pipeline health")) return false;
        if (receipt.completed()) {
            if (!expect(receipt.completedPath == rawPath && receipt.completedSessionId == read.identity.sessionId &&
                            receipt.framesWritten == 2, "completed pipeline identity disagrees with actual binary evidence"))
                return false;
        } else if (!expect(receipt.failureStage == RecordingFailureStage::Finalize && receipt.completedPath.empty() &&
                               receipt.completedSessionId == 0 && receipt.framesWritten == 0,
                           "failed pipeline receipt fabricated completed identity")) return false;
        const auto receiptCopy = receipt;
        const std::string rawBytes = readText(rawPath);
        if (!expect(&receipt == &pipeline.shutdown() && receipt.status == receiptCopy.status &&
                        receipt.completedPath == receiptCopy.completedPath && receipt.framesWritten == receiptCopy.framesWritten &&
                        readText(rawPath) == rawBytes,
                    "repeated terminal receipt access retried publication or changed raw evidence")) return false;
        const auto retired = pipeline.capture(sourceTime + .02);
        const auto* rejected = std::get_if<TrackingPipeline::TrackingFailure>(&retired);
        if (!expect(rejected && rejected->reason == TrackingPipeline::CaptureFailureReason::PipelineRetired &&
                        source.samples == sourceSamples,
                    "shared finalizer left a sampling pipeline active")) return false;

        std::array<std::string, 5> documents;
        for (std::size_t i = 0; i < suffixes.size(); ++i) {
            const auto recorded = rawPath + suffixes[i];
            const auto fallback = evidence.sessionDir + "/" + rolling[i];
            documents[i] = readText(failed ? fallback : recorded);
            if (!expect(!documents[i].empty() && !std::filesystem::exists(failed ? recorded : fallback),
                        "shared finalizer attached failed recording identity or lost independent sidecars")) return false;
        }
        const auto& context = documents[3];
        const auto termination = earlierHostFailure ? SessionTerminationReason::HostFailure :
            required && failed ? SessionTerminationReason::RecordingFailed : SessionTerminationReason::FrameLimit;
        const auto& failure = run.firstOperationalFailure;
        if (!expect(field(context, "recordingState", failed ? "failed" : "completed") &&
                        field(context, "terminationReason", sessionTerminationReasonName(termination)) &&
                        number(context, "completedSessionSteps", 2) && number(context, "recordedTrackingFrames", failed ? 0 : 2) &&
                        number(context, "recordingSessionId", failed ? std::uint64_t{0} : read.identity.sessionId) &&
                        field(context, "stage", operationalFailureStageName(failure.stage)) &&
                        field(context, "resultKind", operationalResultKindName(failure.resultKind)) &&
                        number(context, "result", failure.result) && number(context, "nativeStage", failure.nativeStage) &&
                        field(context, "message", failure.message.data()) && field(context, "detail", failure.detail.data()),
                    "persisted context lost final recording authority, run policy or first failure")) return false;
        const auto saved = loadCareerProfile(careerPath);
        if (!expect(incomplete ? readText(careerPath) == careerBefore : saved.sessionsPlayed == prior.sessionsPlayed + 1,
                    "shared finalizer applied the wrong career eligibility policy")) return false;
        if (mode == Mode::Healthy && !required && !earlierHostFailure && !flushed)
            replayFixture = {rawPath, evidence.sessionDir};
    }
    XRSample sample;
    const unsigned samples = source.samples;
    (void)source.sample(sample);
    return expect(source.samples == samples + 1 && descriptorCount() == descriptors,
                  "shared finalization leaked a descriptor or destroyed the borrowed source");
}

bool checkReplay(const ReplayFixture& fixture) {
    if (!expect(!fixture.recording.empty(), "healthy originating fixture missing for replay")) return false;
    std::vector<std::pair<std::string, std::string>> snapshots;
    snapshots.emplace_back(fixture.recording, readText(fixture.recording));
    snapshots.emplace_back(fixture.sessionDir + "/career.json", readText(fixture.sessionDir + "/career.json"));
    for (std::size_t i = 0; i < suffixes.size(); ++i) {
        const std::string path = fixture.recording + suffixes[i];
        snapshots.emplace_back(path, readText(path));
        const auto fallback = fixture.sessionDir + "/" + rolling[i];
        if (!writeSidecarText(fallback, "originating rolling artifact\n")) return false;
        snapshots.emplace_back(fallback, readText(fallback));
    }
    BorrowedSource source;
    auto config = configFor(source);
    config.replayPath = fixture.recording;
    config.replayOnce = true;
    TrackingPipeline pipeline(config);
    if (!expect(pipeline.replaying() && pipeline.beginRecording(fixture.sessionDir).status ==
                    TrackingPipeline::RecordingStartStatus::ReplayReadOnly, "replay did not retain read-only source policy"))
        return false;
    SessionRuntime session(std::make_unique<ProbeGame>());
    SessionRunResult run(0);
    run.terminationReason = SessionTerminationReason::ReplayComplete;
    std::array<TrackingFrame, 2> frames;
    if (!captureTwo(pipeline, session, run, frames)) return false;
    SessionRunPlan plan;
    plan.replayRun = true;
    plan.interpretationKind = SessionInterpretationKind::CurrentRuntimeReinterpretation;
    plan.replayIdentity = pipeline.replayIdentity();
    const auto quality = fixtureQuality();
    const SessionEvidencePlan evidence{.sessionDir = fixture.sessionDir, .screenshot = {}};
    if (!expect(finalizeSessionRun({evidence, plan, quality, pipeline, session, run}) == 0 &&
                    !run.firstOperationalFailure.present() && source.samples == 0 &&
                    pipeline.shutdown().status == RecordingFinalizationStatus::NotAttempted,
                "replay finalization started originating work or invented a recording failure")) return false;
    for (const auto& [path, before] : snapshots)
        if (!expect(readText(path) == before, "shared replay finalization rewrote originating evidence")) return false;
    return true;
}

bool checkNotAttempted(const std::filesystem::path& root) {
    const SessionEvidencePlan evidence{.sessionDir = (root / "no-recording").string(), .screenshot = {}};
    std::filesystem::create_directories(evidence.sessionDir);
    TrackingPipeline pipeline;
    SessionRuntime session(std::make_unique<ProbeGame>());
    SessionRunResult run(0);
    run.terminationReason = SessionTerminationReason::FrameLimit;
    SessionRunPlan plan;
    plan.recordingPolicy = RecordingPolicy::Disabled;
    std::array<TrackingFrame, 2> frames;
    if (!captureTwo(pipeline, session, run, frames)) return false;
    const auto quality = fixtureQuality();
    const int exit = finalizeSessionRun({evidence, plan, quality, pipeline, session, run});
    const auto context = readText(evidence.sessionDir + "/context_last.json");
    return expect(exit == 0 && !run.firstOperationalFailure.present() &&
                      pipeline.shutdown().status == RecordingFinalizationStatus::NotAttempted &&
                      field(context, "recordingState", "disabled") && number(context, "recordedTrackingFrames", 0) &&
                      number(context, "completedSessionSteps", 2) &&
                      loadCareerProfile(evidence.sessionDir + "/career.json").sessionsPlayed == 1,
                  "never-attempted recording became a failed or incomplete session");
}

bool checkTimedRecordingBinding(const std::filesystem::path& root) {
    const auto directory=root/"timed-recording";
    const auto recordingDir=directory/"recordings";
    const auto sessionDir=directory/"review";
    std::filesystem::create_directories(sessionDir);
    BorrowedSource source;
    TrackingPipeline pipeline(configFor(source));
    if(!expect(pipeline.beginRecording(recordingDir.string()).started(),"timed recording admission"))return false;
    SessionRuntime session(std::make_unique<ProbeGame>());
    SessionRunResult run(0,true);
    run.terminationReason=SessionTerminationReason::WallTimeLimit;
    std::array<TrackingFrame,2> frames;
    if(!captureTwo(pipeline,session,run,frames))return false;
    const auto image=(directory/"selected.ppm").string();
    if(!expect(run.screenshotEvidence.selectTargetFrame(2),"timed screenshot selection"))return false;
    PresentationCaptureStamp stamp;
    stamp.graphicsProfile=GraphicsProfile::Desktop;
    stamp.graphicsDetail=GraphicsDetail::Low;
    stamp.qualityGeneration=1;
    stamp.stylePublicationSha256=std::string(64,'b');
    stamp.publishedStyleCount=1;
    stamp.verifiedStyleTextureCacheBytes=1024;
    run.screenshotEvidence.markAdmission(true,std::move(stamp));
    const std::uint8_t pixels[]{20,30,40,255};
    completeScreenshotCapture(run.screenshotEvidence,{
        mgfx::vk::CaptureStatus::Completed,true,{1,1,VK_FORMAT_R8G8B8A8_UNORM,pixels}},image);
    if(!expect(run.screenshotEvidence.succeeded(),"timed screenshot publication"))return false;
    run.desktopTimedTest={.enabled=true,.durationSeconds=7,.captureAfterSeconds=5,
        .firstConfirmedStep=1,.selectedStep=2,.firstConfirmedAfterStartSeconds=.1,
        .captureElapsedSeconds=5.1,.endElapsedSeconds=7.1,.captureConfirmed=true};
    SessionRunPlan plan;plan.recordingPolicy=RecordingPolicy::Required;plan.termination.recordingRequired=true;
    const auto quality=fixtureQuality();
    run.graphicsQuality=makeGraphicsQualityControlSnapshot(quality.graphics);
    SessionEvidencePlan evidence{.sessionDir=sessionDir.string(),.screenshot={.path=image,.timed=true}};
    if(!expect(finalizeSessionRun({evidence,plan,quality,pipeline,session,run})==0,
               "timed recording finalization failed"))return false;
    const auto& recorded=pipeline.shutdown();
    if(!expect(recorded.completed() && recorded.framesWritten==2,"timed recording receipt"))return false;
    const std::string recordingPath(recorded.completedPath);
    const auto text=readText(recordingPath+".desktop-timing.json");
    const auto timing=nlohmann::json::parse(text,nullptr,false);
    if(!expect(timing.is_object() && timing.size()==14 &&
               timing.value("schema","")=="mdojoxr.desktop-timed-capture.v1" &&
               timing.value("recordingSessionId",std::uint64_t{})==recorded.completedSessionId &&
               timing.value("frames",0)==2 && timing.value("selectedStep",0)==2 &&
               timing.value("captureConfirmed",false) && timing.value("screenshotStatus","")=="published" &&
               timing.value("terminationReason","")=="wall-time-limit" &&
               timing.value("captureElapsedSeconds",0.)==5.1 && timing.value("endElapsedSeconds",0.)==7.1,
               "timing receipt lost recording/step/clock provenance"))return false;
    const auto presentation=nlohmann::json::parse(readText(recordingPath+".presentation.json"),nullptr,false);
    if(!expect(presentation.is_object() && presentation.value("requestedFrame",0)==2,
               "presentation sidecar did not bind the selected frame"))return false;

    const auto missingDir=root/"timed-no-recording";
    std::filesystem::create_directories(missingDir);
    TrackingPipeline missingPipeline;
    SessionRuntime missingSession(std::make_unique<ProbeGame>());
    SessionRunResult missing(0,true);
    missing.terminationReason=SessionTerminationReason::WallTimeLimit;
    missing.desktopTimedTest.enabled=true;missing.desktopTimedTest.durationSeconds=7;
    missing.desktopTimedTest.captureAfterSeconds=5;
    missing.screenshotEvidence.markNotReached();
    std::array<TrackingFrame,2> missingFrames;
    if(!captureTwo(missingPipeline,missingSession,missing,missingFrames))return false;
    SessionRunPlan noRecording;noRecording.recordingPolicy=RecordingPolicy::Disabled;
    SessionEvidencePlan missingEvidence{.sessionDir=missingDir.string(),.screenshot={.path={},.timed=true}};
    if(!expect(finalizeSessionRun({missingEvidence,noRecording,quality,missingPipeline,missingSession,missing})==1,
               "timed capture without recording did not fail"))return false;
    for(const auto& entry:std::filesystem::directory_iterator(missingDir))
        if(entry.path().string().ends_with(".desktop-timing.json"))
            return expect(false,"unbound timed receipt was published");
    return true;
}

bool checkDomainFailureFinalization(const std::filesystem::path& root,
                                   session_failure_fixture::Fault fault,
                                   unsigned completed, bool nonStandard) {
    using namespace session_failure_fixture;
    const bool failed = fault != Fault::None;
    const auto directory = root / "domain-evidence";
    std::filesystem::remove_all(directory);
    const SessionEvidencePlan evidence{.sessionDir = (directory / "review").string(), .screenshot = {}};
    std::filesystem::create_directories(evidence.sessionDir);
    CareerProfile prior;
    prior.sessionsPlayed = 7;
    const auto careerPath = evidence.sessionDir + "/career.json";
    if (!writeCareerProfile(careerPath, prior)) return false;
    const auto careerBefore = readText(careerPath);
    BorrowedSource source;
    TrackingPipeline tracking(configFor(source));
    if (!tracking.beginRecording((directory / "recordings").string()).started()) return false;
    auto game = std::make_unique<Game>();
    auto* gameProbe = game.get();
    SessionRuntime session(std::move(game));
    SessionRunResult run(0);
    run.terminationReason = SessionTerminationReason::FrameLimit;
    std::vector<TrackingFrame> rawFrames;
    for (unsigned i = 0; i < completed; ++i) {
        auto capture = tracking.capture(i * .02);
        const auto* sample = std::get_if<TrackingPipeline::TrackingSample>(&capture);
        if (!sample) return false;
        rawFrames.push_back(sample->frame);
        (void)run.sourceContinuity.observe(sample->frame);
        (void)session.step(sample->simulationTimeSeconds, sample->frame);
    }
    const Evidence before(session);
    if (failed) {
        gameProbe->arm(fault, nonStandard);
        auto capture = tracking.capture(completed * .02);
        const auto* sample = std::get_if<TrackingPipeline::TrackingSample>(&capture);
        if (!sample) return false;
        rawFrames.push_back(sample->frame); // Raw acceptance precedes the failed domain attempt.
        (void)run.sourceContinuity.observe(sample->frame);
        bool original = false;
        try {
            (void)session.step(sample->simulationTimeSeconds, sample->frame);
        } catch (...) {
            original = std::current_exception() == gameProbe->failure;
        }
        if (!expect(original, "finalization fixture lost the original domain exception")) return false;
        run.failHost(OperationalFailureStage::SessionExecution, "domain failure probe", "test-only domain fault");
        gameProbe->poisonProjections = true;
    }
    const auto hudReads = gameProbe->hudReads, summaryReads = gameProbe->summaryReads;
    const auto firstFailure = run.firstOperationalFailure;
    const auto samples = source.samples;
    const auto quality = fixtureQuality();
    run.graphicsQuality = makeGraphicsQualityControlSnapshot(quality.graphics);
    SessionRunPlan plan;
    plan.recordingPolicy = RecordingPolicy::Required;
    plan.termination.recordingRequired = true;
    const int exit = finalizeSessionRun({evidence, plan, quality, tracking, session, run});
    const auto& receipt = tracking.shutdown();
    const std::string rawPath(receipt.completedPath);
    const auto raw = readBinarySessionFrames(rawPath);
    if (!expect(exit == (failed ? 1 : 0) && run.hostFailure == failed &&
                    sameFailure(firstFailure, run.firstOperationalFailure) && before.preserved(session) &&
                    gameProbe->hudReads == hudReads && gameProbe->summaryReads == summaryReads &&
                    gameProbe->ticks == completed + (failed ? 1U : 0U) && source.samples == samples &&
                    receipt.completed() && receipt.framesWritten == rawFrames.size() &&
                    raw.ok && raw.frames.size() == rawFrames.size() &&
                    std::memcmp(raw.frames.data(), rawFrames.data(), rawFrames.size() * sizeof(TrackingFrame)) == 0,
                "domain-failure finalization reprojected damaged state or lost independent raw evidence")) return false;
    const auto context = readText(rawPath + ".context.json");
    if (!expect(readText(rawPath + ".combat.json") ==
                    combatSummaryJson(before.snapshot.combat, nullptr, receipt.completedSessionId) &&
                readText(rawPath + ".movement.json") ==
                    movementSummaryJson(before.snapshot.movement, nullptr, receipt.completedSessionId) &&
                number(context, "completedSessionSteps", completed) &&
                number(context, "recordedTrackingFrames", rawFrames.size()) &&
                field(context, "recordingState", "completed") &&
                field(context, "terminationReason", failed ? "host-failure" : "frame-limit") &&
                // The manifest commits a complete recording-sized result.
                // Honest partial summaries cannot authorize that receipt.
                std::filesystem::exists(rawPath + ".outcome.json") == !failed &&
                (failed ? readText(careerPath) == careerBefore
                        : loadCareerProfile(careerPath).sessionsPlayed == prior.sessionsPlayed + 1),
                "persisted domain evidence/counts or incomplete-run progression policy changed")) return false;
    std::printf("domain finalization: %s, %u completed/%zu recorded, retained projections PASS\n",
                failed ? "failed" : "healthy", completed, rawFrames.size());
    return true;
}

bool checkDomainFailureFinalizationGroup(const std::filesystem::path& root) {
    using session_failure_fixture::Fault;
    return checkDomainFailureFinalization(root, Fault::None, 2, false) &&
        checkDomainFailureFinalization(root, Fault::Update, 0, false) &&
        checkDomainFailureFinalization(root, Fault::Summary, 2, true);
}

} // namespace

void* operator new(std::size_t bytes) { return allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocate(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

int main(int argc, char** argv) {
    const bool failureOnly = argc == 3 && std::strcmp(argv[2], "--failed-step-only") == 0;
    if (argc < 2 || argc > 3 || (argc == 3 && !failureOnly)) return 1;
    try {
        const auto root = std::filesystem::path(argv[1]) / "shared-finalizer-contract";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        if (!checkDomainFailureFinalizationGroup(root)) return 1;
        if (!failureOnly && !checkTimedRecordingBinding(root)) return 1;
        if (failureOnly) {
            std::filesystem::remove_all(root);
            return 0;
        }
        ReplayFixture replay;
        unsigned cases = 0;
        for (Mode mode : {Mode::Healthy, Mode::ShutdownStandard, Mode::ShutdownOther,
                          Mode::CopyStandard, Mode::CopyOther}) {
            for (bool required : {false, true}) {
                for (bool earlier : {false, true}) {
                    if (!checkRecorded(root, mode, required, earlier, false, replay)) return 1;
                    ++cases;
                }
            }
        }
        for (Mode mode : {Mode::ShutdownStandard, Mode::CopyStandard}) {
            if (!checkRecorded(root, mode, false, false, true, replay)) return 1;
            ++cases;
        }
        if (!checkReplay(replay) || !checkNotAttempted(root)) return 1;
        cases += 2;
        std::filesystem::remove_all(root);
        std::printf("session_finalization_contract: OK (%u cases)\n", cases);
        return 0;
    } catch (const std::exception& error) {
        probe.armed = false;
        std::fprintf(stderr, "FAIL: unexpected fixture exception: %s\n", error.what());
    } catch (...) {
        probe.armed = false;
        std::fprintf(stderr, "FAIL: unexpected nonstandard fixture exception\n");
    }
    return 1;
}
