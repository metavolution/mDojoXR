#include <cstdio>
#include <limits>

#include "mgfx/vk/FrameOutcome.h"
#include "mgfx/RenderTargetRebuildPolicy.h"
#include "mgfx/SceneExtentPolicy.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool checkSubmissionAndPresentationFacts() {
    using mgfx::vk::FrameOutcome;
    using mgfx::vk::frameOutcomePresentationConfirmed;
    using mgfx::vk::frameOutcomeSubmitted;

    if (frameOutcomeSubmitted(FrameOutcome::SkippedZeroExtent) ||
        frameOutcomeSubmitted(FrameOutcome::SkippedSwapchainRecreated) ||
        frameOutcomeSubmitted(FrameOutcome::SkippedRenderTargetRebuildFailed) ||
        frameOutcomeSubmitted(FrameOutcome::SkippedImageUnavailable) ||
        frameOutcomeSubmitted(FrameOutcome::SkippedRenderTargetRetirementPending)) {
        return fail("pre-submit outcomes were classified as submitted");
    }
    if (!frameOutcomeSubmitted(FrameOutcome::SubmittedPresented) ||
        !frameOutcomeSubmitted(FrameOutcome::SubmittedSwapchainRecreated) ||
        !frameOutcomeSubmitted(FrameOutcome::SubmittedSwapchainRecreationDeferred)) {
        return fail("submitted outcomes lost queue-submission evidence");
    }
    if (!frameOutcomePresentationConfirmed(FrameOutcome::SubmittedPresented) ||
        frameOutcomePresentationConfirmed(FrameOutcome::SubmittedSwapchainRecreated) ||
        frameOutcomePresentationConfirmed(FrameOutcome::SubmittedSwapchainRecreationDeferred) ||
        frameOutcomePresentationConfirmed(FrameOutcome::SkippedImageUnavailable) ||
        frameOutcomePresentationConfirmed(FrameOutcome::SkippedZeroExtent) ||
        frameOutcomePresentationConfirmed(FrameOutcome::SkippedSwapchainRecreated) ||
        frameOutcomePresentationConfirmed(FrameOutcome::SkippedRenderTargetRebuildFailed) ||
        frameOutcomePresentationConfirmed(FrameOutcome::SkippedRenderTargetRetirementPending)) {
        return fail("presentation confirmation was not conservative");
    }
    return true;
}

bool checkRenderTargetRebuildRetryBoundary() {
    mgfx::RenderTargetRebuildState state;
    const VkExtent2D failedExtent{1280, 720};
    const VkExtent2D retryExtent{1440, 900};

    if (state.blocks(failedExtent)) {
        return fail("new rebuild state unexpectedly blocked presentation");
    }
    state.block(failedExtent);
    if (!state.blocks(failedExtent)) {
        return fail("failed rebuild did not suspend its extent");
    }
    if (state.blocks(retryExtent)) {
        return fail("failed rebuild blocked a later resize retry");
    }
    state.block(7, failedExtent);
    if (!state.blocks(7, failedExtent) || state.blocks(8, failedExtent)) {
        return fail("same-size replacement generation did not reopen rebuild retry");
    }
    state.clear();
    if (state.blocks(7, failedExtent) || state.blockedPresentationGeneration != 0 ||
        state.blockedExtent.width != 0 ||
        state.blockedExtent.height != 0) {
        return fail("successful rebuild did not clear suspension state");
    }
    state.block(8, failedExtent, VkExtent2D{960, 540});
    if (!state.blocks(8, failedExtent, VkExtent2D{960, 540}) ||
        state.blocks(8, failedExtent, VkExtent2D{640, 360}) ||
        state.blocks(9, failedExtent, VkExtent2D{960, 540})) {
        return fail("scene extent did not participate in failed generation identity");
    }
    state.clear();
    if (state.blockedSceneExtent.width || state.blockedSceneExtent.height) {
        return fail("scene extent suspension survived successful commit");
    }
    return true;
}

bool checkSceneExtent() {
    for (const auto scale : {1.0f, 0.75f, 0.5f, 0.25f}) {
        const auto extent = mgfx::resolveSceneExtent({1680, 1760}, scale);
        if (extent.width != unsigned(1680 * scale) || extent.height != unsigned(1760 * scale))
            return fail("scene scale resolved incorrect Quest dimensions");
    }
    const auto odd = mgfx::resolveSceneExtent({101, 103}, 0.75f);
    const auto tiny = mgfx::resolveSceneExtent({1, 1}, 0.5f);
    const auto zero = mgfx::resolveSceneExtent({0, 720}, 1.0f);
    const auto maximum = mgfx::resolveSceneExtent({UINT32_MAX, UINT32_MAX}, 1.0f);
    if (odd.width != 75 || odd.height != 77 || tiny.width != 1 || tiny.height != 1 ||
        zero.width != 0 || zero.height != 0 || maximum.width != UINT32_MAX)
        return fail("scene extent floor/minimum/suspension/overflow policy failed");
    for (const auto scale : {0.0f, 0.24f, 1.01f, std::numeric_limits<float>::infinity(),
                             std::numeric_limits<float>::quiet_NaN()}) {
        try {
            (void)mgfx::resolveSceneExtent({1680, 1760}, scale);
            return fail("invalid scene scale admitted");
        } catch (const std::invalid_argument&) {}
    }
    return true;
}

}  // namespace

int main() {
    if (!checkSubmissionAndPresentationFacts() || !checkRenderTargetRebuildRetryBoundary() ||
        !checkSceneExtent()) return 1;
    std::printf("frame outcome contract ok\n");
    return 0;
}
