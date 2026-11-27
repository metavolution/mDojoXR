// Contract: session/TrackingTransitionEffects.h — source-segment changes
// re-anchor only ephemeral domain/presentation history.

#include <cstdio>

#include "session/TrackingSourceContinuity.h"
#include "session/TrackingTransitionEffects.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool hasNoEffects(mdojo::TrackingTransitionEffects effects) {
    return !effects.reanchorKinematicHistory && !effects.resetPresentationHistory;
}

bool hasBothEffects(mdojo::TrackingTransitionEffects effects) {
    return effects.reanchorKinematicHistory && effects.resetPresentationHistory;
}

bool checkTransitionEffectsFollowOnlyKnownSourceEdges() {
    mdojo::TrackingSourceContinuity continuity;
    mdojo::TrackingFrame frame{};
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber);

    if (!hasNoEffects(mdojo::resolveTrackingTransitionEffects(continuity.observe(frame))) ||
        !hasNoEffects(mdojo::resolveTrackingTransitionEffects(continuity.observe(frame)))) {
        return fail("initial or stable source emitted history-reset effects");
    }

    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::Desktop);
    if (!hasBothEffects(mdojo::resolveTrackingTransitionEffects(continuity.observe(frame)))) {
        return fail("known source change did not emit both required effects");
    }
    if (!hasNoEffects(mdojo::resolveTrackingTransitionEffects(continuity.observe(frame)))) {
        return fail("stable source after a transition repeated reset effects");
    }

    frame.sourceKind = 255;
    if (!hasNoEffects(mdojo::resolveTrackingTransitionEffects(continuity.observe(frame))) ||
        continuity.transitions() != 1) {
        return fail("invalid source generated effects or changed review provenance");
    }
    return true;
}

bool checkEffectsCannotCarryCaptureTruth() {
    const mdojo::TrackingTransitionEffects effects =
        mdojo::resolveTrackingTransitionEffects(true);
    // The value is intentionally only two ephemeral commands.  In particular
    // it holds no TrackingFrame/reference, recorder, replay, persistence, or
    // gameplay data that could become an alternate source of session truth.
    return hasBothEffects(effects) ? true
                                 : fail("transition effects lost their explicit commands");
}

}  // namespace

int main() {
    if (!checkTransitionEffectsFollowOnlyKnownSourceEdges()) return 1;
    if (!checkEffectsCannotCarryCaptureTruth()) return 1;
    std::puts("tracking transition effects contract ok");
    return 0;
}
