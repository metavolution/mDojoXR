// Contract: app/TrackingTransitionNotice.h + render/DojoHud.h — a source
// handoff becomes one submitted tactical cue and never masquerades as loss.

#include <cstdio>

#include "app/TrackingTransitionNotice.h"
#include "render/DojoHud.h"

namespace {

constexpr float kFbW = 1280.0f;
constexpr float kFbH = 720.0f;

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

const mdojo::HudLine* findLine(const mdojo::HudLayout& layout, const char* text) {
    for (std::size_t i = 0; i < layout.count; ++i) {
        if (std::strcmp(layout.lines[i].text, text) == 0) return &layout.lines[i];
    }
    return nullptr;
}

bool checkNoticeLifetimeAndSubmissionGate() {
    mdojo::TrackingTransitionNotice notice;
    notice.observeTransition(false);
    if (notice.pending()) return fail("stable source created a handoff notice");

    notice.observeTransition(true);
    if (!notice.pending()) return fail("source handoff did not create a notice");
    notice.observePresentation(mgfx::vk::FrameOutcome::SkippedZeroExtent, true);
    if (!notice.pending()) return fail("skipped frame consumed handoff notice");
    notice.observePresentation(mgfx::vk::FrameOutcome::SubmittedPresented, false);
    if (!notice.pending()) return fail("unrendered handoff notice was consumed");
    notice.observePresentation(mgfx::vk::FrameOutcome::SubmittedPresented, true);
    return !notice.pending() ? true : fail("submitted rendered notice remained pending");
}

bool checkHudCueIsExplicitAndCautious() {
    mdojo::HudLayout hidden;
    mdojo::appendTrackingTransitionBanner(hidden, false, kFbW, kFbH);
    if (hidden.count != 0) return fail("inactive handoff cue consumed HUD capacity");

    mdojo::HudLayout shown;
    mdojo::appendTrackingTransitionBanner(shown, true, kFbW, kFbH);
    const mdojo::HudLine* line = findLine(
        shown, "SOURCE HANDOFF - MOTION HISTORY RESET");
    if (line == nullptr || line->color != mdojo::hud::kTrackingCautionColor ||
        line->anchorPx.y != kFbH * 0.47f) {
        return fail("handoff cue was not explicit caution presentation");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkNoticeLifetimeAndSubmissionGate()) return 1;
    if (!checkHudCueIsExplicitAndCautious()) return 1;
    std::puts("tracking transition notice contract ok");
    return 0;
}
