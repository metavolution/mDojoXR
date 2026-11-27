#include <cstdio>

#include "mgfx/vk/XRFrameReceipt.h"
#include "app/QuestRecoveryRetryPolicy.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

}  // namespace

int main() {
    using namespace mgfx::vk;

    XRFrameReceipt receipt{};
    if (receipt.failed() || receipt.sessionEnded() || receipt.projectionReady()) {
        return fail("default receipt is not inert") ? 0 : 1;
    }

    receipt.disposition = XRFrameDisposition::Begun;
    receipt.frameBegun = true;
    receipt.shouldRender = true;
    receipt.predictedDisplayTime = 123456789;
    receipt.locatedViewCount = 2;
    receipt.waitedImageCount = 2;
    receipt.submittedImageCount = 1;
    if (receipt.projectionReady()) {
        return fail("partial stereo submission became projection-ready") ? 0 : 1;
    }

    receipt.submittedImageCount = 2;
    receipt.releasedImageCount = 1;
    if (receipt.projectionReady()) {
        return fail("partially released stereo family became projection-ready") ? 0 : 1;
    }

    receipt.releasedImageCount = 2;
    if (!receipt.projectionReady()) {
        return fail("complete released stereo family was not projection-ready") ? 0 : 1;
    }

    receipt.disposition = XRFrameDisposition::Failed;
    receipt.failureStage = XRFrameStage::WaitImage;
    receipt.nativeResult = 1;
    if (!mdojo::questImageWaitNeedsReconstruction(receipt))
        return fail("a retained timed-out eye must request whole-island recovery") ? 0 : 1;
    auto unrelated = receipt;
    unrelated.failureStage = XRFrameStage::WaitFrame;
    if (mdojo::questImageWaitNeedsReconstruction(unrelated))
        return fail("wait-frame failures must not inherit image ownership recovery") ? 0 : 1;
    unrelated = receipt;
    unrelated.nativeResult = -1;
    if (mdojo::questImageWaitNeedsReconstruction(unrelated))
        return fail("unrelated XR failures must retain their fatal path") ? 0 : 1;
    if (!receipt.failed() || receipt.projectionReady()) {
        return fail("failed XR frame remained projection-ready") ? 0 : 1;
    }

    receipt = {};
    receipt.disposition = XRFrameDisposition::SessionEnded;
    if (!receipt.sessionEnded()) {
        return fail("session-ended receipt lost terminal state") ? 0 : 1;
    }

    std::puts("XR frame receipt contract ok");
    return 0;
}
