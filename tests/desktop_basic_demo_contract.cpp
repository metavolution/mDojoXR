// Real desktop input -> canonical admission -> durable session -> Basic rules.
// No renderer, recorder, injected hits, retuned targets or mutable arena fixture.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>

#include "app/SessionRuntime.h"
#include "gameplay/SimpleDojoMode.h"
#include "tracking/CanonicalTrackingFrameBuilder.h"
#include "tracking/DesktopDemoSequence.h"
#include "tracking/DesktopTrackingSource.h"
#include "tracking/TrackingFrameValidation.h"

namespace {
using namespace mdojo;

void require(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

SessionSummary runRoute(int hz, double sourceOrigin = 0.) {
    DesktopTrackingSource source;
    CanonicalTrackingFrameBuilder builder;
    auto owned = std::make_unique<SimpleDojoMode>();
    auto& game = *owned;
    SessionRuntime session(std::move(owned));
    TrackingFrame previous;
    bool hasPrevious = false;
    bool firstCycleObserved = false;
    SessionSummary firstCycle{};
    unsigned assistedReturns = 0, guardCues = 0;
    double elapsed = 0.;
    std::uint32_t step = 0;
    constexpr std::array<double, 4> irregularDeltas{.01, .033, .02, .025};
    while (true) {
        const double time = sourceOrigin + elapsed;
        const float dt = step ? static_cast<float>(time - previous.appTimeSeconds) : 0.0f;
        const auto input = sampleDesktopBasicDemoSequence(step, elapsed);
        require(input.moveX == 0 && input.moveY == 0 && input.moveZ == 0,
                "playable route cannot walk away from its anchored targets");
        const auto sample = source.sample(input, time, dt);
        const auto canonical = builder.previewFrame(sample, time, TrackingSourceKind::Desktop,
                                                    DesktopTrackingSource::bodyCalibration());
        require(trackingFrameValidationIssue(canonical, hasPrevious ? &previous : nullptr) ==
                    TrackingFrameValidationIssue::None, "route produced invalid canonical input");
        builder.acceptFrame();
        const auto completed = session.step(time, canonical);
        require(!completed.kinematicContinuityBroken, "normal cadence must retain contact continuity");
        require(session.completedSteps() == builder.nextFrameIndex(), "one session step per admitted frame");
        require(canonical.appTimeSeconds == time && canonical.frameIndex == step,
                "session cannot rewrite canonical source time or index");
        for (const auto& cue : game.arena().cues()) {
            if (cue.id == CueId::BoltDeflect && cue.assistedContact && !cue.impactMotionAvailable)
                ++assistedReturns;
            if (cue.id == CueId::OffHandBlock) {
                require(!cue.assistedContact, "off-hand contact must remain distinct from arcade assistance");
                ++guardCues;
            }
        }
        if (!firstCycleObserved && elapsed >= 15.) {
            firstCycle = game.summary();
            firstCycleObserved = true;
        }
        previous = canonical;
        hasPrevious = true;
        if (elapsed >= 30.) break;
        elapsed = hz > 0 ? std::min(30., static_cast<double>(step + 1) / hz)
                         : std::min(30., elapsed + irregularDeltas[step % irregularDeltas.size()]);
        ++step;
    }
    const auto summary = game.summary();
    std::printf("demo %s hz=%d origin=%.0f: cuts=%u deflections=%u blocks=%u hits=%u score=%u; first-cycle=%u/%u/%u\n",
                hz > 0 ? "fixed" : "irregular", hz, sourceOrigin,
                summary.basicDrill.targetActions, summary.deflections, summary.offHandBlocks,
                summary.hitsTaken, summary.score, firstCycle.basicDrill.targetActions,
                firstCycle.deflections, firstCycle.offHandBlocks);
    require(firstCycleObserved && firstCycle.basicDrill.targetActions > 0 &&
            firstCycle.deflections > 0 && firstCycle.offHandBlocks > 0,
            "complete first demo cycle must produce cuts, returns and off-hand blocks");
    require(summary.basicDrill.targetActions > firstCycle.basicDrill.targetActions &&
            summary.deflections > firstCycle.deflections && summary.offHandBlocks > firstCycle.offHandBlocks,
            "second cycle must produce its own cuts, returns and off-hand blocks");
    require(assistedReturns > 0, "actual desktop grip must exercise explicit automatic returns");
    require(guardCues == summary.offHandBlocks, "off-hand outcome and cue authority must agree");
    require(session.completedSteps() == step + 1 && std::abs(session.sourceElapsedSeconds() - 30.) < 1.e-9,
            "route must finish at30 source seconds without duplicate session steps");
    return summary;
}

void checkInputBoundary() {
    static_assert(desktopSequenceWorkloadControl(DesktopSequenceMode::BasicDemo) ==
                  "scripted-desktop-basic-demo-v3-source-time");
    static_assert(desktopSequenceWorkloadControl(DesktopSequenceMode::Benchmark) ==
                  "scripted-desktop-benchmark-v1-fixed-60hz-input");
    const auto toggled = sampleDesktopBasicDemoSequence(900, 0.);
    require(toggled.offHandGuard && !toggled.block && toggled.aimX == 0.,
            "local zero route origin must not fall back to completed-step benchmark time");
    const auto released = sampleDesktopBasicDemoSequence(900, 14.5);
    require(!released.swing && !released.autoSwing && !released.block && !released.offHandGuard,
            "the final second must release every demo button");
    DesktopInputState live;
    live.moveX = 1.;
    const auto overridden = mergeDesktopDemoInput(live, toggled);
    require(overridden.moveX == 1. && !overridden.offHandGuard,
            "operator override must retain actual live input instead of forcing support posture");
}
} // namespace

int main() {
    try {
        checkInputBoundary();
        for (int hz : {30, 40, 60, 72, 144, 0}) (void)runRoute(hz);
        (void)runRoute(60, 600.);
        std::puts("desktop Basic demo contract: PASS (seven cadences/origins)");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "desktop Basic demo contract: FAIL: %s\n", error.what());
        return 1;
    }
}
