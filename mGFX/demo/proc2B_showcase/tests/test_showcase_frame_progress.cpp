#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "../ShowcaseFrameProgress.h"

namespace {
using mgfx::proc2b_showcase::ShowcaseFrameProgress;
using Action = mgfx::proc2b_showcase::ShowcaseFrameAction;
using Outcome = mgfx::vk::FrameOutcome;
int checks = 0;
int failures = 0;

void require(bool value, const char* message) {
    ++checks;
    if (!value) { ++failures; std::cerr << "[FAIL] " << message << '\n'; }
}

constexpr std::array continuing{
    Outcome::SkippedZeroExtent, Outcome::SkippedSwapchainRecreated,
    Outcome::SkippedImageUnavailable, Outcome::SkippedPresentationUnavailable,
    Outcome::SubmittedPresented, Outcome::SubmittedSwapchainRecreated,
    Outcome::SubmittedSwapchainRecreationDeferred, Outcome::SubmittedPresentationSkipped,
};

void continuingContract() {
    for (const auto outcome : continuing) {
        ShowcaseFrameProgress bounded(2);
        require(bounded.observe(outcome) == Action::Continue && bounded.attempts() == 1 &&
                    !bounded.failure(), "normal submit/suspension/recreation must continue");
        require(bounded.observe(outcome) == Action::Complete && bounded.attempts() == 2 &&
                    !bounded.failure(), "attempt budget must complete even without visible presentation");
        require(bounded.observe(Outcome::SubmittedPresented) == Action::Complete &&
                    bounded.attempts() == 2, "completed budget must not consume additional attempts");

        ShowcaseFrameProgress interactive(0);
        for (unsigned frame = 0; frame < 4; ++frame)
            require(interactive.observe(outcome) == Action::Continue &&
                        interactive.attempts() == frame + 1,
                    "explicit interactive mode must not acquire an implicit frame limit");
    }
    ShowcaseFrameProgress large(std::numeric_limits<int>::max());
    require(large.observe(Outcome::SubmittedPresented) == Action::Continue,
            "maximum admitted limit must retain positive bounded meaning");
    bool rejected = false;
    try { ShowcaseFrameProgress invalid(-1); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "direct callers cannot turn a negative limit into an unsigned budget");
}

void failureContract() {
    for (const auto& [outcome, message] : {
            std::pair{Outcome::SkippedRenderTargetRebuildFailed, "render-target rebuild"},
            std::pair{Outcome::SurfaceReplacementRequired, "surface requires replacement"},
            std::pair{Outcome::DeviceReconstructionRequired, "device requires reconstruction"},
            std::pair{static_cast<Outcome>(255), "unrecognized frame outcome"}}) {
        for (const auto limit : {0, 1, 2}) {
            ShowcaseFrameProgress progress(limit);
            require(progress.observe(outcome) == Action::Failed && progress.attempts() == 1 &&
                        progress.failure() == outcome,
                    "presentation failure must win over completion at the budget boundary");
            require(std::string_view(progress.failureDiagnostic()).find(message) != std::string_view::npos,
                    "diagnostic must retain the typed cause without native-string inference");
            require(progress.observe(Outcome::SubmittedPresented) == Action::Failed &&
                        progress.attempts() == 1 && progress.failure() == outcome,
                    "later calls cannot erase terminal failure or advance the attempt count");
            require(progress.observe(Outcome::DeviceReconstructionRequired) == Action::Failed &&
                        progress.failure() == outcome,
                    "first failure must survive a different later native fault");
        }
    }
    ShowcaseFrameProgress progress(3);
    require(progress.observe(Outcome::SkippedZeroExtent) == Action::Continue,
            "minimized frame may precede a recoverable host event");
    require(progress.observe(Outcome::SurfaceReplacementRequired) == Action::Failed &&
                progress.attempts() == 2,
            "a fault after earlier progress must terminate before the next native frame");
}
} // namespace

int main() {
    continuingContract();
    failureContract();
    std::cout << "Showcase frame progress: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
