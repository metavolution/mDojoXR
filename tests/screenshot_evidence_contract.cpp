// Contract: app/ScreenshotEvidence.h — app interpretation of a requested
// screenshot's lifecycle. Vulkan owns native readback; this covers only the
// bounded host-side state that determines whether evidence was published.

#include <cstdio>
#include <string>

#include "app/ScreenshotEvidence.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

mdojo::PresentationCaptureStamp captureStamp() {
    return {
        .graphicsProfile = mdojo::GraphicsProfile::Desktop,
        .graphicsDetail = mdojo::GraphicsDetail::High,
        .qualityGeneration = 3,
        .stylePublicationSha256 = std::string(64, 'a'),
        .publishedStyleCount = 2,
        .verifiedStyleTextureCacheBytes = 4096,
        .hexGlow = true,
        .ledBars = true,
        .starfield = true,
        .starCount = 512,
        .nebulaCount = 3,
    };
}

bool checkNotRequested() {
    mdojo::ScreenshotEvidence evidence(0);
    return !evidence.requested() && !evidence.succeeded() &&
                   evidence.status() == mdojo::ScreenshotEvidenceStatus::NotRequested
               ? true
               : fail("disabled capture has the wrong state");
}

bool checkPublished() {
    mdojo::ScreenshotEvidence evidence(12);
    evidence.markAdmission(true, captureStamp());
    evidence.markPublication(true);
    return evidence.succeeded() &&
                   evidence.status() == mdojo::ScreenshotEvidenceStatus::Published
               ? true
               : fail("accepted published capture was not successful");
}

bool checkFailurePaths() {
    mdojo::ScreenshotEvidence rejected(1);
    rejected.markAdmission(false, captureStamp());
    if (rejected.succeeded() || rejected.status() !=
                                    mdojo::ScreenshotEvidenceStatus::AdmissionRejected) {
        return fail("rejected admission was not preserved");
    }

    mdojo::ScreenshotEvidence failed(1);
    failed.markAdmission(true, captureStamp());
    failed.markReadbackFailure(false);
    if (failed.succeeded() || failed.status() !=
                                  mdojo::ScreenshotEvidenceStatus::ReadbackFailed) {
        return fail("readback failure was not preserved");
    }

    mdojo::ScreenshotEvidence cancelled(1);
    cancelled.markAdmission(true, captureStamp());
    cancelled.markReadbackFailure(true);
    return !cancelled.succeeded() &&
                   cancelled.status() == mdojo::ScreenshotEvidenceStatus::Cancelled
               ? true
               : fail("cancelled capture was not preserved");
}

bool checkTerminalGuards() {
    mdojo::ScreenshotEvidence notReached(5);
    notReached.markNotReached();
    notReached.markAdmission(true, captureStamp());
    if (notReached.status() != mdojo::ScreenshotEvidenceStatus::NotReached) {
        return fail("not-reached capture accepted a late admission");
    }

    mdojo::ScreenshotEvidence retired(5);
    retired.markAdmission(true, captureStamp());
    retired.markRetirementFailure();
    retired.markPublication(true);
    return retired.status() == mdojo::ScreenshotEvidenceStatus::ReadbackFailed
               ? true
               : fail("retirement failure accepted a late publication");
}

bool checkTargetFrameIntegrity() {
    for (const bool admitted : {false, true}) {
        mdojo::ScreenshotEvidence skipped(5);
        if (admitted) skipped.markAdmission(true, captureStamp());
        skipped.markTargetFrameSkipped();
        skipped.markNotReached();
        skipped.markAdmission(true, captureStamp());
        skipped.markReadbackFailure(true);
        skipped.markPublication(true);
        skipped.markRetirementFailure();
        if (skipped.succeeded() ||
            skipped.status() != mdojo::ScreenshotEvidenceStatus::TargetFrameSkipped ||
            std::string(skipped.detailName()) != "target-frame-not-submitted" ||
            (skipped.captureStamp() != nullptr) != admitted) {
            return fail("scheduled/admitted skip lost exact-step evidence or accepted a late outcome");
        }
    }
    mdojo::ScreenshotEvidence earlyTermination(5);
    earlyTermination.markNotReached();
    return earlyTermination.status() == mdojo::ScreenshotEvidenceStatus::NotReached &&
                   std::string(earlyTermination.detailName()) == "frame-not-reached"
               ? true
               : fail("termination before the target step was mislabeled as a skip");
}

bool checkSkipPreservesSpecificTerminalOutcomes() {
    using Status = mdojo::ScreenshotEvidenceStatus;
    for (const auto terminal : {Status::NotRequested, Status::AdmissionRejected,
                               Status::ReadbackFailed, Status::Cancelled,
                               Status::PublicationFailed, Status::BindingFailed,
                               Status::Published, Status::NotReached,
                               Status::TargetFrameSkipped}) {
        mdojo::ScreenshotEvidence evidence(terminal == Status::NotRequested ? 0 : 5);
        switch (terminal) {
            case Status::NotRequested: break;
            case Status::NotReached: evidence.markNotReached(); break;
            case Status::AdmissionRejected:
                evidence.markAdmission(false, captureStamp(), "admission-busy");
                break;
            case Status::TargetFrameSkipped: evidence.markTargetFrameSkipped(); break;
            default:
                evidence.markAdmission(true, captureStamp());
                if (terminal == Status::ReadbackFailed || terminal == Status::Cancelled)
                    evidence.markReadbackFailure(terminal == Status::Cancelled, "unsupported-format");
                else {
                    evidence.markPublication(terminal != Status::PublicationFailed);
                    if (terminal == Status::BindingFailed) evidence.markBindingFailure();
                }
                break;
        }
        if (evidence.status() != terminal) return fail("invalid terminal-state fixture");
        const std::string detail = evidence.detailName();
        const bool hadStamp = evidence.captureStamp() != nullptr;
        evidence.markTargetFrameSkipped();
        evidence.markNotReached();
        evidence.markRetirementFailure();
        if (evidence.status() != terminal || detail != evidence.detailName() ||
            (evidence.captureStamp() != nullptr) != hadStamp) {
            return fail("skip/teardown replaced a specific terminal outcome or stamp");
        }
    }
    return true;
}

bool checkPublicationReceiptOwnership() {
    mdojo::ScreenshotEvidence evidence(1);
    evidence.markAdmission(true, captureStamp());
    mdojo::ScreenshotPublicationReceipt receipt{23, 0x1234};
    evidence.markPublication(true, 2, 2, receipt);
    const auto retained = evidence;
    receipt = {999, 0xffff};
    evidence.markPublication(true, 9, 9, receipt);
    evidence.markBindingFailure();
    if (evidence.publicationReceipt() == nullptr || retained.publicationReceipt() == nullptr ||
        *evidence.publicationReceipt() != *retained.publicationReceipt() ||
        evidence.publicationReceipt()->imageBytes != 23 ||
        evidence.publicationReceipt()->imageFnv1a64 != 0x1234 ||
        evidence.publishedWidth() != 2 || evidence.publishedHeight() != 2)
        return fail("publication identity was borrowed or overwritten after completion");
    mdojo::ScreenshotEvidence failed(1);
    failed.markAdmission(true, captureStamp());
    failed.markPublication(false, 2, 2, receipt);
    mdojo::ScreenshotEvidence unknown(1);
    unknown.markAdmission(true, captureStamp());
    unknown.markPublication(true, 2, 2, mdojo::ScreenshotPublicationReceipt{});
    return !failed.succeeded() && failed.publicationReceipt() == nullptr &&
                   unknown.succeeded() && unknown.publicationReceipt() == nullptr
               ? true : fail("failed or unknown publication fabricated a byte identity");
}

}  // namespace

int main() {
    bool ok = true;
    ok &= checkNotRequested();
    ok &= checkPublished();
    ok &= checkFailurePaths();
    ok &= checkTerminalGuards();
    ok &= checkTargetFrameIntegrity();
    ok &= checkSkipPreservesSpecificTerminalOutcomes();
    ok &= checkPublicationReceiptOwnership();
    if (!ok) return 1;
    std::puts("screenshot_evidence_contract: OK");
    return 0;
}
