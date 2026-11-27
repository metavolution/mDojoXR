// Contract: app/SubmittedPresentationNotice.h — a one-shot operator cue is
// retained through skipped/unrendered frames and clears only after submission.

#include <cstdio>

#include "app/SubmittedPresentationNotice.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool checkSubmissionGatedLifecycle() {
    mdojo::SubmittedPresentationNotice notice;
    if (notice.pending()) return fail("new notice unexpectedly pending");

    notice.raise();
    notice.observePresentation(mgfx::vk::FrameOutcome::SkippedZeroExtent, true);
    if (!notice.pending()) return fail("skipped frame consumed pending notice");
    notice.observePresentation(mgfx::vk::FrameOutcome::SubmittedPresented, false);
    if (!notice.pending()) return fail("unrendered notice was consumed");
    notice.observePresentation(mgfx::vk::FrameOutcome::SubmittedSwapchainRecreated, true);
    if (notice.pending()) return fail("submitted rendered notice was not consumed");

    notice.raise();
    notice.clear();
    return !notice.pending() ? true : fail("explicit cancellation did not clear notice");
}

}  // namespace

int main() {
    if (!checkSubmissionGatedLifecycle()) return 1;
    std::puts("submitted presentation notice contract ok");
    return 0;
}
