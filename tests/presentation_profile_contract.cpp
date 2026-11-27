// Contract: app/FrameStats.h + mgfx/vk/FrameOutcome.h — host cadence and
// submitted-frame profiling stay separate. Submission is deliberately not
// presentation confirmation, and skipped outcomes do not pollute the
// submitted-frame histogram.

#include <cmath>
#include <cstdio>

#include "app/FrameStats.h"
#include "mgfx/vk/FrameOutcome.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool near(double a, double b, double epsilon = 1e-9) {
    return std::fabs(a - b) <= epsilon;
}

bool checkOutcomeSplit() {
    using mgfx::vk::FrameOutcome;

    const struct Sample {
        FrameOutcome outcome;
        double seconds;
    } samples[] = {
        {FrameOutcome::SkippedZeroExtent, 0.040},
        {FrameOutcome::SubmittedPresented, 0.010},
        {FrameOutcome::SkippedSwapchainRecreated, 0.080},
        {FrameOutcome::SkippedRenderTargetRebuildFailed, 0.120},
        {FrameOutcome::SubmittedSwapchainRecreated, 0.020},
        {FrameOutcome::SkippedImageUnavailable, 0.030},
        {FrameOutcome::SubmittedSwapchainRecreationDeferred, 0.025},
    };

    mdojo::FrameStats hostSteps;
    mdojo::SubmittedFrameStats submittedFrames;
    for (const Sample& sample : samples) {
        hostSteps.addFrame(sample.seconds);
        submittedFrames.observe(mgfx::vk::frameOutcomeSubmitted(sample.outcome), sample.seconds);
    }

    if (hostSteps.frames() != 7 || submittedFrames.stats().frames() != 3) {
        return fail("submitted frames were not separated from host steps");
    }
    if (!near(hostSteps.averageMs(), 46.42857142857143) ||
        !near(submittedFrames.stats().averageMs(), 18.333333333333332)) {
        return fail("host and submitted timing averages are wrong");
    }
    if (!near(submittedFrames.stats().maxMs(), 25.0)) {
        return fail("submitted/recreated outcome did not count as submitted");
    }
    return true;
}

bool checkNoSubmittedFrames() {
    mdojo::SubmittedFrameStats submittedFrames;
    submittedFrames.observe(false, 0.010);
    submittedFrames.observe(false, 0.200);
    return submittedFrames.stats().frames() == 0 &&
                   near(submittedFrames.stats().averageMs(), 0.0) &&
                   near(submittedFrames.stats().percentileMs(95.0), 0.0)
               ? true
               : fail("all-skipped sequence fabricated submitted timing");
}

}  // namespace

int main() {
    const bool ok = checkOutcomeSplit() && checkNoSubmittedFrames();
    if (!ok) return 1;
    std::puts("presentation_profile_contract: OK");
    return 0;
}
