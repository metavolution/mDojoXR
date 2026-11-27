#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

#include "app/SessionRunResult.h"

namespace {

using namespace mdojo;

int checks = 0;

bool check(bool condition, const char* message) {
    ++checks;
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

bool hostFailureCopiesFirstCause() {
    SessionRunResult result(-1);
    char message[] = "frame preparation failed";
    char detail[] = "borrowed native receipt";
    result.failHost(OperationalFailureStage::OpenXRFramePreparation,
                    message, detail, OperationalResultKind::OpenXR, -7, 3);
    message[0] = 'X';
    detail[0] = 'X';
    // Recovery and cleanup can fail too; neither may erase the original cause.
    result.failHost(OperationalFailureStage::PresentationRecovery,
                    "reconstruction failed", nullptr,
                    OperationalResultKind::RecoveryResult, -4);
    result.recordPresentationRetirement(-4, "capture-readback-retirement");
    result.recordPresentationRetirement(0, "presentation-island-retirement");
    result.recordPresentationRetirement(-2, "presentation-island-retirement");
    const auto& first = result.firstOperationalFailure;
    return check(result.hostFailure &&
                 result.terminationReason == SessionTerminationReason::HostFailure,
                 "host failure did not publish terminal disposition") &&
           check(first.stage == OperationalFailureStage::OpenXRFramePreparation &&
                 first.resultKind == OperationalResultKind::OpenXR &&
                 first.result == -7 && first.nativeStage == 3,
                 "later failure replaced typed native provenance") &&
           check(std::strcmp(first.message.data(), "frame preparation failed") == 0 &&
                 std::strcmp(first.detail.data(), "borrowed native receipt") == 0,
                 "failure retained borrowed text or lost the first cause") &&
           check(result.presentationRetirement.failed() &&
                 result.presentationRetirement.nativeResult == -4,
                 "first-cause preservation suppressed retirement evidence");
}

bool retirementPreservesDurableTermination() {
    for (const auto reason : {SessionTerminationReason::WindowClosed,
                              SessionTerminationReason::FrameLimit,
                              SessionTerminationReason::SourceTimeLimit,
                              SessionTerminationReason::RecordingFailed,
                              SessionTerminationReason::ReplayComplete,
                              SessionTerminationReason::GameplayComplete}) {
        SessionRunResult result(-1);
        result.terminationReason = reason;
        result.recordPresentationRetirement(-4);
        const auto& first = result.firstOperationalFailure;
        if (!check(!result.hostFailure && result.terminationReason == reason,
                   "cleanup failure rewrote durable session disposition") ||
            !check(first.stage == OperationalFailureStage::PresentationRetirement &&
                   first.resultKind == OperationalResultKind::Vulkan && first.result == -4,
                   "cleanup failure lost its typed operational diagnostic")) return false;
    }
    SessionRunResult clean(-1);
    clean.recordPresentationRetirement(0);
    return check(clean.presentationRetirement.status == PresentationRetirementStatus::Completed &&
                 !clean.firstOperationalFailure.present() && !clean.hostFailure,
                 "successful retirement manufactured a failure");
}

bool failureStorageRemainsBounded() {
    SessionRunResult result(-1);
    char oversized[512];
    std::memset(oversized, 'a', sizeof(oversized));
    oversized[sizeof(oversized) - 1] = '\0';
    result.failHost(OperationalFailureStage::TrackingCapture, oversized, nullptr);
    const auto& first = result.firstOperationalFailure;
    return check(first.textTruncated && first.message.back() == '\0' &&
                 std::strlen(first.message.data()) == first.message.size() - 1 &&
                 first.detail.front() == '\0',
                 "failure update violated bounded/null-safe text storage");
}

bool retirementRetainsFirstFailureAndCopiedPhase() {
    for (const auto laterResult : {0, -2, -4}) {
        for (const int captureState : {0, 1, 2}) {
            SessionRunResult result(captureState == 0 ? -1 : 5);
            result.terminationReason = SessionTerminationReason::FrameLimit;
            if (captureState != 0) result.screenshotEvidence.markAdmission(true, {});
            if (captureState == 2) result.screenshotEvidence.markPublication(true);
            const auto screenshotStatus = result.screenshotEvidence.status();
            const bool screenshotSucceeded = result.screenshotEvidence.succeeded();
            char phase[] = "capture-readback-retirement";
            result.recordPresentationRetirement(-4, phase);
            phase[0] = 'X';
            result.recordPresentationRetirement(laterResult, "presentation-island-retirement");
            const auto& first = result.firstOperationalFailure;
            if (!check(result.presentationRetirement.failed() &&
                       result.presentationRetirement.nativeResult == -4,
                       "later cleanup erased/replaced the first failed retirement result") ||
                !check(first.stage == OperationalFailureStage::PresentationRetirement &&
                       first.resultKind == OperationalResultKind::Vulkan && first.result == -4 &&
                       std::strcmp(first.detail.data(), "capture-readback-retirement") == 0,
                       "retirement phase was borrowed or relabeled by later cleanup") ||
                !check(!result.hostFailure &&
                       result.terminationReason == SessionTerminationReason::FrameLimit &&
                       result.screenshotEvidence.status() == screenshotStatus &&
                       result.screenshotEvidence.succeeded() == screenshotSucceeded,
                       "retirement receipt changed durable termination or screenshot truth")) return false;
        }
    }
    return true;
}

bool cleanCaptureDoesNotHideLaterIslandFailure() {
    SessionRunResult result(-1);
    result.terminationReason = SessionTerminationReason::ReplayComplete;
    result.recordPresentationRetirement(0);
    if (!check(!result.firstOperationalFailure.present(),
               "successful capture retirement manufactured a first failure")) return false;
    char phase[] = "presentation-island-retirement";
    result.recordPresentationRetirement(-2, phase);
    phase[0] = 'X';
    result.recordPresentationRetirement(0, "later successful wait");
    return check(result.presentationRetirement.failed() &&
                 result.presentationRetirement.nativeResult == -2 &&
                 result.firstOperationalFailure.result == -2 &&
                 std::strcmp(result.firstOperationalFailure.detail.data(),
                             "presentation-island-retirement") == 0,
                 "clean capture hid a later island failure or borrowed its phase") &&
           check(!result.hostFailure &&
                 result.terminationReason == SessionTerminationReason::ReplayComplete &&
                 !result.screenshotEvidence.requested() && !result.screenshotEvidence.succeeded(),
                 "island failure changed replay termination or fabricated screenshot success");
}

mgfx::vk::XRFrameReceipt failedXRFrame(std::int32_t code = -2) {
    return {
        .disposition = mgfx::vk::XRFrameDisposition::Failed,
        .failureStage = mgfx::vk::XRFrameStage::EndFrame,
        .nativeResult = code,
        .predictedDisplayTime = 987654321,
        .shouldRender = true,
        .frameBegun = false,
        .projectionSubmitted = true,
        .locatedViewCount = 2,
        .acquiredImageCount = 2,
        .waitedImageCount = 2,
        .submittedImageCount = 2,
        .releasedImageCount = 1,
    };
}

bool sameXRReceipt(const mgfx::vk::XRFrameReceipt& a,
                   const mgfx::vk::XRFrameReceipt& b) {
    // Compare values, not struct padding; every retained observation matters.
    return a.disposition == b.disposition && a.failureStage == b.failureStage &&
           a.nativeResult == b.nativeResult && a.predictedDisplayTime == b.predictedDisplayTime &&
           a.shouldRender == b.shouldRender && a.frameBegun == b.frameBegun &&
           a.projectionSubmitted == b.projectionSubmitted &&
           a.locatedViewCount == b.locatedViewCount &&
           a.acquiredImageCount == b.acquiredImageCount &&
           a.waitedImageCount == b.waitedImageCount &&
           a.submittedImageCount == b.submittedImageCount &&
           a.releasedImageCount == b.releasedImageCount;
}

bool xrReceiptRetentionIsCopiedAndSticky() {
    using namespace mgfx::vk;
    for (const auto code : {-2, -7, std::numeric_limits<std::int32_t>::min()}) {
        SessionRunResult result(-1);
        auto receipt = failedXRFrame(code);
        const auto expected = receipt;
        result.retainXRFrameFailure(receipt);
        receipt = {}; // The native producer can reset its receipt next frame.
        if (!check(result.xrFrameFailure && sameXRReceipt(*result.xrFrameFailure, expected),
                   "retained XR receipt borrowed or lost producer fields") ||
            !check(!result.firstOperationalFailure.present(),
                   "retention published an XR cause before exception handling")) return false;

        result.retainXRFrameFailure(receipt);
        auto later = failedXRFrame(-42);
        later.failureStage = XRFrameStage::WaitImage;
        later.predictedDisplayTime = 123;
        result.retainXRFrameFailure(later);
        result.publishXRFrameFailure();
        result.publishXRFrameFailure();
        result.recordPresentationRetirement(-4);
        const auto& first = result.firstOperationalFailure;
        if (!check(result.xrFrameFailure && sameXRReceipt(*result.xrFrameFailure, expected),
                   "later success/failure replaced the first retained XR receipt") ||
            !check(first.stage == OperationalFailureStage::SessionExecution &&
                   first.resultKind == OperationalResultKind::OpenXR && first.result == code &&
                   first.nativeStage == static_cast<std::uint32_t>(XRFrameStage::EndFrame) &&
                   std::strcmp(first.message.data(), "OpenXR frame failed") == 0 &&
                   first.detail.front() == '\0' && !first.textTruncated,
                   "XR publication or later retirement changed exact first-cause evidence")) return false;
    }
    return true;
}

bool xrNonfailuresAreInert() {
    using namespace mgfx::vk;
    SessionRunResult result(-1);
    result.terminationReason = SessionTerminationReason::ReplayComplete;
    for (const auto disposition : {XRFrameDisposition::Idle, XRFrameDisposition::Begun,
                                   XRFrameDisposition::Skipped, XRFrameDisposition::Presented,
                                   XRFrameDisposition::SessionEnded}) {
        XRFrameReceipt receipt;
        receipt.disposition = disposition;
        result.retainXRFrameFailure(receipt);
        result.publishXRFrameFailure();
        if (!check(!result.xrFrameFailure && !result.firstOperationalFailure.present() &&
                   !result.hostFailure && result.terminationReason == SessionTerminationReason::ReplayComplete,
                   "nonfailed XR receipt manufactured a failure or changed termination")) return false;
    }
    return true;
}

bool xrPublicationPreservesDurableTermination() {
    for (const auto reason : {SessionTerminationReason::WindowClosed,
                              SessionTerminationReason::FrameLimit,
                              SessionTerminationReason::SourceTimeLimit,
                              SessionTerminationReason::RecordingFailed,
                              SessionTerminationReason::ReplayComplete,
                              SessionTerminationReason::GameplayComplete}) {
        SessionRunResult result(5);
        result.terminationReason = reason;
        result.screenshotEvidence.markAdmission(true, {});
        result.screenshotEvidence.markPublication(true, 32, 24);
        result.presentation.submittedFrames = 9;
        result.presentation.confirmedFrames = 8;
        result.retainXRFrameFailure(failedXRFrame());
        for (int repetition = 0; repetition < 3; ++repetition) {
            result.publishXRFrameFailure();
            if (!check(result.terminationReason == reason && !result.hostFailure &&
                       result.screenshotEvidence.succeeded() &&
                       result.screenshotEvidence.publishedWidth() == 32 &&
                       result.screenshotEvidence.publishedHeight() == 24 &&
                       result.presentation.submittedFrames == 9 &&
                       result.presentation.confirmedFrames == 8 &&
                       result.acceptedStepCadenceStats.frames() == 0 &&
                       result.graphicsQuality.requestSerial == 0 &&
                       !result.presentationRetirement.failed(),
                       "XR evidence publication changed durable/presentation facts")) return false;
        }
    }
    return true;
}

bool xrUnwindPublicationPreservesOriginalException() {
    SessionRunResult result(-1);
    try {
        // Exercise actual C++ unwinding into the production retention method.
        // This test scope does not stand in for native frame close/pairing.
        struct RetainOnExit {
            SessionRunResult& result;
            ~RetainOnExit() { result.retainXRFrameFailure(failedXRFrame()); }
        } retain{result};
        throw std::runtime_error("original submission exception");
    } catch (const std::exception& error) {
        if (!check(result.xrFrameFailure && !result.firstOperationalFailure.present(),
                   "unwind retention outranked the exception before its catch")) return false;
        result.failHost(OperationalFailureStage::SessionExecution, error.what(),
                        "original Vulkan cause", OperationalResultKind::Vulkan, -4);
    }
    result.publishXRFrameFailure();
    result.publishXRFrameFailure();
    const auto& first = result.firstOperationalFailure;
    return check(result.hostFailure && result.terminationReason == SessionTerminationReason::HostFailure &&
                 first.resultKind == OperationalResultKind::Vulkan && first.result == -4 &&
                 first.nativeStage == 0 &&
                 std::strcmp(first.message.data(), "original submission exception") == 0 &&
                 std::strcmp(first.detail.data(), "original Vulkan cause") == 0 &&
                 result.xrFrameFailure && result.xrFrameFailure->nativeResult == -2,
                 "deferred XR publication replaced the original exception or lost closure evidence");
}

bool xrPublicationPreservesEarlierCause() {
    SessionRunResult result(-1);
    result.failHost(OperationalFailureStage::TrackingCapture, "original tracking failure");
    result.retainXRFrameFailure(failedXRFrame());
    result.publishXRFrameFailure();
    return check(result.firstOperationalFailure.stage == OperationalFailureStage::TrackingCapture &&
                 result.firstOperationalFailure.resultKind == OperationalResultKind::None &&
                 result.firstOperationalFailure.result == 0 && result.xrFrameFailure &&
                 result.xrFrameFailure->nativeResult == -2,
                 "XR publication replaced a previously observed non-native cause");
}

static_assert(noexcept(std::declval<SessionRunResult&>().failHost(
    OperationalFailureStage::SessionExecution, nullptr)));
static_assert(noexcept(std::declval<SessionRunResult&>().recordPresentationRetirement(0)));
static_assert(noexcept(std::declval<SessionRunResult&>().retainXRFrameFailure({})));
static_assert(noexcept(std::declval<SessionRunResult&>().publishXRFrameFailure()));

}  // namespace

int main() {
    if (!hostFailureCopiesFirstCause() || !retirementPreservesDurableTermination() ||
        !failureStorageRemainsBounded() || !retirementRetainsFirstFailureAndCopiedPhase() ||
        !cleanCaptureDoesNotHideLaterIslandFailure() ||
        !xrReceiptRetentionIsCopiedAndSticky() || !xrNonfailuresAreInert() ||
        !xrPublicationPreservesDurableTermination() ||
        !xrUnwindPublicationPreservesOriginalException() ||
        !xrPublicationPreservesEarlierCause()) return 1;
    std::printf("session_run_failure_contract: %d checks, PASS\n", checks);
    return 0;
}
