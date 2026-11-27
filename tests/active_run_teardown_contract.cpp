#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "app/ActiveRunTeardown.h"
#include "mgfx/vk/CaptureLifecycle.h"

// Exercise the real shared transaction without constructing SessionExecution,
// a device or a window. Native completion is injected at CaptureLifecycle's
// existing wait/read seam; image publication itself has a separate contract.
namespace {
using namespace mdojo;

bool check(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

enum class Event { FinishCaptures, Wait, ReadPixels, Callback, CancelCaptures, AudioStop, RetireIsland };

struct Trace {
    std::array<Event, 12> events{};
    std::size_t count = 0;
    bool overflow = false;
    void push(Event event) noexcept {
        if (count < events.size()) events[count++] = event;
        else overflow = true;
    }
    bool matches(std::initializer_list<Event> expected) const {
        if (overflow || count != expected.size()) return false;
        std::size_t i = 0;
        for (const auto event : expected) if (events[i++] != event) return false;
        return true;
    }
};

struct FrameLoopFixture {
    Trace& trace;
    mgfx::vk::CaptureLifecycle captures{1};
    VkResult waitResult = VK_SUCCESS;
    const std::array<std::uint8_t, 4> pixels{0x11, 0x22, 0x33, 0xff};

    VkResult finishCaptures() noexcept {
        trace.push(Event::FinishCaptures);
        return captures.finishAfterRetirement(
            [&] { trace.push(Event::Wait); return waitResult; },
            [&](std::size_t) { trace.push(Event::ReadPixels); return pixels.data(); });
    }
    void cancelCaptures() noexcept {
        trace.push(Event::CancelCaptures);
        captures.stop();
    }
};

struct PresentationFixture {
    FrameLoopFixture loop;
    SessionRunResult& result;
    VkResult retirementResult = VK_SUCCESS;
    std::uint32_t transitionsSeenAtRetirement = 0;
    std::uint64_t qualitySeenAtRetirement = 0;
    FrameLoopFixture& frameLoop() noexcept { return loop; }
    VkResult retire() noexcept {
        loop.trace.push(Event::RetireIsland);
        transitionsSeenAtRetirement = result.sourceContinuity.transitions();
        qualitySeenAtRetirement = result.graphicsQuality.effectiveGeneration;
        return retirementResult;
    }
};

class AudioFixture final : public audio::AudioEngine {
public:
    explicit AudioFixture(Trace& trace) : m_trace(trace) {}
    unsigned stops = 0;
    bool start() override { return true; }
    void submit(const audio::PlayRequest&) override {}
    void stop() noexcept override { ++stops; m_trace.push(Event::AudioStop); }
    const char* backendName() const override { return "teardown-contract"; }
private:
    Trace& m_trace;
};

struct Fixture {
    Trace trace;
    SessionRunResult result;
    TrackingSourceContinuity continuity;
    GraphicsQualityControlSnapshot quality;
    PresentationFixture presentation;
    AudioFixture audio;
    unsigned callbacks = 0;

    explicit Fixture(int targetFrame = -1)
        : result(targetFrame), presentation{{trace}, result}, audio(trace) {
        TrackingFrame frame;
        (void)continuity.observe(frame);
        frame.sourceKind = static_cast<std::uint8_t>(TrackingSourceKind::Desktop);
        (void)continuity.observe(frame);
        frame.sourceKind = static_cast<std::uint8_t>(TrackingSourceKind::MockSaber);
        (void)continuity.observe(frame);
        quality.requested = resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::Low);
        quality.requestSerial = 11;
        quality.effectiveGeneration = 7;
        quality.rejectedRequests = 2;
        quality.pending = true;
        result.terminationReason = SessionTerminationReason::FrameLimit;
    }

    bool queueCapture(bool submitted, bool reuseCallerFacts = false) {
        auto& captures = presentation.loop.captures;
        const auto admitted = captures.request([this, reuseCallerFacts](const mgfx::vk::CaptureOutcome& outcome) {
            trace.push(Event::Callback);
            ++callbacks;
            if (reuseCallerFacts) {
                // Reuse a caller-owned value after the terminal boundary. The
                // receipt must keep its input snapshot, not alias this storage.
                TrackingFrame next;
                (void)continuity.observe(next);
            }
            if (outcome.status == mgfx::vk::CaptureStatus::Completed)
                result.screenshotEvidence.markPublication(true);
            else
                result.screenshotEvidence.markReadbackFailure(
                    outcome.status == mgfx::vk::CaptureStatus::Cancelled, "readback-failed");
        });
        if (admitted != mgfx::vk::CaptureAdmission::Accepted) return false;
        result.screenshotEvidence.markAdmission(true, {});
        if (submitted) {
            if (!captures.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr})) return false;
            captures.markSubmitted(0);
        }
        return true;
    }

    void teardown() {
        completeActiveRunTeardown(result, continuity, audio, quality, &presentation);
    }
    bool finalFacts(SessionTerminationReason reason = SessionTerminationReason::FrameLimit) const {
        const auto& copied = result.graphicsQuality;
        return check(result.terminationReason == reason && audio.stops == 1,
                     "cleanup changed durable termination or audio shutdown count") &&
               check(result.sourceContinuity.transitions() == 2 && result.sourceContinuity.mixed() &&
                     sameGraphicsSelection(copied.requested, quality.requested) &&
                     sameGraphicsSelection(copied.effective, quality.effective) &&
                     copied.requestSerial == 11 && copied.effectiveGeneration == 7 &&
                     copied.rejectedRequests == 2 && copied.pending,
                     "terminal source/quality facts were lost") &&
               check(presentation.transitionsSeenAtRetirement == 2 &&
                     presentation.qualitySeenAtRetirement == 7,
                     "island retirement ran before terminal facts were copied") &&
               check(!presentation.loop.captures.queued() && !presentation.loop.captures.submitted(0),
                     "capture callback/storage escaped the terminal transaction");
    }
};

bool checkNoPresentationStillStopsAudioAndCopiesFacts() {
    Fixture f(5);
    completeActiveRunTeardown(f.result, f.continuity, f.audio, f.quality,
                              static_cast<PresentationFixture*>(nullptr));
    return check(f.trace.matches({Event::AudioStop}) && f.audio.stops == 1,
                 "null island caused native work or skipped audio stop") &&
           check(f.result.screenshotEvidence.status() == ScreenshotEvidenceStatus::NotReached &&
                 f.result.sourceContinuity.transitions() == 2 &&
                 f.result.graphicsQuality.effectiveGeneration == 7 &&
                 f.result.presentationRetirement.status == PresentationRetirementStatus::NotRequired &&
                 !f.result.firstOperationalFailure.present() && !f.result.hostFailure &&
                 f.result.terminationReason == SessionTerminationReason::FrameLimit,
                 "null-island cleanup invented retirement/failure or lost terminal facts");
}

bool checkUnreachedAndQueuedCapturesKeepTheirOwnMeaning() {
    Fixture unreached(5);
    unreached.teardown();
    if (!unreached.finalFacts() ||
        !check(unreached.result.screenshotEvidence.status() == ScreenshotEvidenceStatus::NotReached &&
               unreached.trace.matches({Event::FinishCaptures, Event::Wait, Event::AudioStop, Event::RetireIsland}),
               "unreached capture acquired callbacks/pixels or lost its status")) return false;
    for (const bool skipped : {false, true}) {
        Fixture f(5);
        if (!f.queueCapture(false)) return false;
        if (skipped) f.result.screenshotEvidence.markTargetFrameSkipped();
        f.teardown();
        if (!f.finalFacts() ||
            !check(f.callbacks == 1 && !f.result.screenshotEvidence.succeeded() &&
                   f.result.screenshotEvidence.status() == (skipped
                       ? ScreenshotEvidenceStatus::TargetFrameSkipped : ScreenshotEvidenceStatus::Cancelled) &&
                   f.result.presentationRetirement.status == PresentationRetirementStatus::Completed &&
                   !f.result.firstOperationalFailure.present() &&
                   f.trace.matches({Event::FinishCaptures, Event::Wait, Event::Callback,
                                    Event::AudioStop, Event::RetireIsland}),
                   "queued capture read pixels, escaped cleanup or replaced its specific terminal state")) return false;
    }
    return true;
}

bool checkCompletedCapturePrecedesAudioAndIslandFailure() {
    Fixture f(5);
    if (!f.queueCapture(true, true)) return false;
    f.presentation.retirementResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    f.teardown();
    return f.finalFacts() &&
           check(f.continuity.transitions() == 3 && f.callbacks == 1 && f.result.screenshotEvidence.succeeded(),
                 "completed capture was lost or continuity input was not independently snapshotted") &&
           check(f.result.presentationRetirement.nativeResult == VK_ERROR_OUT_OF_DEVICE_MEMORY &&
                 std::strcmp(f.result.firstOperationalFailure.detail.data(), "presentation-island-retirement") == 0 &&
                 !f.result.hostFailure &&
                 f.trace.matches({Event::FinishCaptures, Event::Wait, Event::ReadPixels, Event::Callback,
                                  Event::AudioStop, Event::RetireIsland}),
                 "completed callbacks/audio/island ordering or failure phase changed");
}

bool checkCaptureFailureCannotBeErasedByIslandResult() {
    for (const bool request : {false, true}) {
        for (const auto islandResult : {VK_SUCCESS, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
            Fixture f(request ? 5 : -1);
            if (request && !f.queueCapture(true)) return false;
            f.presentation.loop.waitResult = VK_ERROR_DEVICE_LOST;
            f.presentation.retirementResult = islandResult;
            f.teardown();
            if (!f.finalFacts() ||
                !check(f.result.presentationRetirement.failed() &&
                       f.result.presentationRetirement.nativeResult == VK_ERROR_DEVICE_LOST &&
                       f.result.firstOperationalFailure.resultKind == OperationalResultKind::Vulkan &&
                       f.result.firstOperationalFailure.result == VK_ERROR_DEVICE_LOST &&
                       std::strcmp(f.result.firstOperationalFailure.detail.data(), "capture-readback-retirement") == 0 &&
                       !f.result.hostFailure,
                       "island result erased the earlier capture-drain code/phase")) return false;
            if (request) {
                if (!check(f.callbacks == 1 &&
                           f.result.screenshotEvidence.status() == ScreenshotEvidenceStatus::ReadbackFailed &&
                           std::strcmp(f.result.screenshotEvidence.detailName(), "readback-failed") == 0 &&
                           f.trace.matches({Event::FinishCaptures, Event::Wait, Event::Callback,
                                            Event::AudioStop, Event::RetireIsland}),
                           "failed capture read pixels or lost its more specific callback outcome")) return false;
            } else if (!check(!f.result.screenshotEvidence.requested() && f.callbacks == 0 &&
                              f.trace.matches({Event::FinishCaptures, Event::Wait, Event::AudioStop, Event::RetireIsland}),
                              "retirement fault without a screenshot invented capture work")) return false;
        }
    }
    return true;
}

bool checkPublishedScreenshotSurvivesLaterCaptureRetirementFailure() {
    Fixture f(5);
    f.result.screenshotEvidence.markAdmission(true, {});
    f.result.screenshotEvidence.markPublication(true);
    f.presentation.loop.waitResult = VK_ERROR_DEVICE_LOST;
    f.teardown();
    return f.finalFacts() && check(f.result.screenshotEvidence.succeeded() && f.callbacks == 0 &&
        f.result.presentationRetirement.nativeResult == VK_ERROR_DEVICE_LOST &&
        f.trace.matches({Event::FinishCaptures, Event::Wait, Event::AudioStop, Event::RetireIsland}),
        "later native retirement replaced completed screenshot truth");
}

bool checkPriorHostFailureCancelsWithoutNativeCaptureWait() {
    Fixture f(5);
    if (!f.queueCapture(true)) return false;
    f.result.failHost(OperationalFailureStage::OpenXRFramePreparation, "original XR failure",
                      "original phase", OperationalResultKind::OpenXR, -7, 3);
    f.presentation.retirementResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    f.teardown();
    return f.finalFacts(SessionTerminationReason::HostFailure) &&
           check(f.result.hostFailure && f.callbacks == 1 &&
                 f.result.screenshotEvidence.status() == ScreenshotEvidenceStatus::Cancelled &&
                 f.result.firstOperationalFailure.stage == OperationalFailureStage::OpenXRFramePreparation &&
                 f.result.firstOperationalFailure.resultKind == OperationalResultKind::OpenXR &&
                 f.result.firstOperationalFailure.result == -7 &&
                 std::strcmp(f.result.firstOperationalFailure.detail.data(), "original phase") == 0 &&
                 f.result.presentationRetirement.nativeResult == VK_ERROR_OUT_OF_DEVICE_MEMORY &&
                 f.trace.matches({Event::CancelCaptures, Event::Callback, Event::AudioStop, Event::RetireIsland}),
                 "prior host failure waited/read capture work, lost first cause or suppressed cleanup evidence");
}
}  // namespace

int main() {
    if (!checkNoPresentationStillStopsAudioAndCopiesFacts() ||
        !checkUnreachedAndQueuedCapturesKeepTheirOwnMeaning() ||
        !checkCompletedCapturePrecedesAudioAndIslandFailure() ||
        !checkCaptureFailureCannotBeErasedByIslandResult() ||
        !checkPublishedScreenshotSurvivesLaterCaptureRetirementFailure() ||
        !checkPriorHostFailureCancelsWithoutNativeCaptureWait()) return 1;
    std::puts("active_run_teardown_contract: OK");
    return 0;
}
