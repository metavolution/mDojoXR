#include <cmath>
#include <cstdio>
#include <limits>

#include "app/SimulationClock.h"

namespace {

bool near(float value, float expected, float tolerance = 1.0e-6f) {
    return std::fabs(value - expected) <= tolerance;
}

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool sameFiniteTiming(const mdojo::SimulationClock::Snapshot& actual,
                      const mdojo::SimulationClock::Snapshot& expected) {
    return std::isfinite(actual.sourceElapsedSeconds) &&
        std::isfinite(actual.rulesElapsedSeconds) &&
        std::isfinite(actual.skippedSourceSeconds) &&
        actual.sourceElapsedSeconds == expected.sourceElapsedSeconds &&
        actual.rulesElapsedSeconds == expected.rulesElapsedSeconds &&
        actual.skippedSourceSeconds == expected.skippedSourceSeconds;
}

bool pausedWithoutPublication(const mdojo::SimulationClock& clock,
                              const mdojo::SimulationClock::AdvanceResult& result,
                              const mdojo::SimulationClock::Snapshot& before) {
    return result.rulesDeltaSeconds == 0.0f &&
        result.continuousSampleDeltaSeconds == 0.0f &&
        result.kinematicContinuityBroken &&
        sameFiniteTiming(clock.snapshot(), before) &&
        clock.timeSeconds() == before.sourceElapsedSeconds;
}

bool checkNormalAndBoundedSteps() {
    mdojo::SimulationClock clock;
    const auto first = clock.advance(10.0);
    if (first.rulesDeltaSeconds != 0.0f || first.continuousSampleDeltaSeconds != 0.0f ||
        first.kinematicContinuityBroken) {
        return fail("first source sample must not advance or break continuity");
    }
    const auto normal = clock.advance(10.02);
    if (!near(normal.rulesDeltaSeconds, 0.02f) ||
        !near(normal.continuousSampleDeltaSeconds, 0.02f) ||
        normal.kinematicContinuityBroken) {
        return fail("normal source step changed");
    }
    const auto duplicateTime = clock.advance(10.02);
    if (duplicateTime.rulesDeltaSeconds != 0.0f ||
        duplicateTime.continuousSampleDeltaSeconds != 0.0f ||
        !duplicateTime.kinematicContinuityBroken) {
        return fail("duplicate source timestamp did not break kinematic continuity");
    }
    const auto stalled = clock.advance(12.0);
    if (!near(stalled.rulesDeltaSeconds,
              static_cast<float>(mdojo::SimulationClock::kMaxStepSeconds)) ||
        stalled.continuousSampleDeltaSeconds != 0.0f ||
        !stalled.kinematicContinuityBroken) {
        return fail("stall-sized source step did not split rules and observation time");
    }
    const mdojo::SimulationClock::Snapshot timing = clock.snapshot();
    if (!near(static_cast<float>(clock.timeSeconds()), 2.0f) ||
        !near(static_cast<float>(timing.sourceElapsedSeconds), 2.0f) ||
        !near(static_cast<float>(timing.rulesElapsedSeconds), 0.12f) ||
        !near(static_cast<float>(timing.skippedSourceSeconds), 1.88f)) {
        return fail("source/rules/skipped timing was not accounted separately");
    }
    return true;
}

bool checkInvalidOrReverseTimeCannotRegressDuration() {
    mdojo::SimulationClock clock;
    clock.advance(4.0);
    clock.advance(4.05);
    const auto before = clock.snapshot();
    const auto reversed = clock.advance(3.0);
    if (!pausedWithoutPublication(clock, reversed, before)) {
        return fail("reverse source time must break continuity without publishing timing");
    }
    const double invalidTimes[] = {std::numeric_limits<double>::quiet_NaN(),
                                  std::numeric_limits<double>::infinity(),
                                  -std::numeric_limits<double>::infinity()};
    for (const double time : invalidTimes) {
        const auto invalid = clock.advance(time);
        if (!pausedWithoutPublication(clock, invalid, before)) {
            return fail("non-finite source time must break continuity without publishing timing");
        }
    }
    const auto recovered = clock.advance(4.10);
    if (!near(recovered.rulesDeltaSeconds, 0.05f) ||
        !near(recovered.continuousSampleDeltaSeconds, 0.05f) ||
        recovered.kinematicContinuityBroken) {
        return fail("clock did not recover at the next monotonic source time");
    }
    const mdojo::SimulationClock::Snapshot timing = clock.snapshot();
    if (!near(static_cast<float>(timing.sourceElapsedSeconds), 0.10f) ||
        !near(static_cast<float>(timing.rulesElapsedSeconds), 0.10f) ||
        !near(static_cast<float>(timing.skippedSourceSeconds), 0.0f)) {
        return fail("invalid samples changed elapsed timing evidence");
    }
    return true;
}

bool checkInvalidInputCannotSeedClock() {
    mdojo::SimulationClock clock;
    const mdojo::SimulationClock::Snapshot empty{};
    const double invalidTimes[] = {std::numeric_limits<double>::quiet_NaN(),
                                  std::numeric_limits<double>::infinity(),
                                  -std::numeric_limits<double>::infinity()};
    for (const double time : invalidTimes) {
        const auto invalid = clock.advance(time);
        if (!pausedWithoutPublication(clock, invalid, empty)) {
            return fail("invalid initial time published a clock origin or totals");
        }
    }
    const auto seed = clock.advance(8.0);
    if (seed.rulesDeltaSeconds != 0.0f || seed.continuousSampleDeltaSeconds != 0.0f ||
        seed.kinematicContinuityBroken || !sameFiniteTiming(clock.snapshot(), empty)) {
        return fail("first finite time after invalid seeds must remain a zero-delta seed");
    }
    const auto next = clock.advance(8.02);
    if (!near(next.rulesDeltaSeconds, 0.02f) ||
        !near(next.continuousSampleDeltaSeconds, 0.02f) || next.kinematicContinuityBroken) {
        return fail("finite seed did not establish the recovery origin");
    }
    return true;
}

bool checkFiniteArithmeticRejectionPreservesOrigin() {
    const double largest = std::numeric_limits<double>::max();
    for (const bool accumulatedOverflow : {false, true}) {
        mdojo::SimulationClock clock;
        clock.advance(-largest);
        if (accumulatedOverflow) {
            // Each subtraction is finite, but two such intervals cannot be
            // represented by the accumulated source/skipped totals.
            clock.advance(0.0);
            if (clock.snapshot().sourceElapsedSeconds != largest ||
                clock.snapshot().skippedSourceSeconds != largest ||
                clock.snapshot().rulesElapsedSeconds != mdojo::SimulationClock::kMaxStepSeconds) {
                return fail("overflow fixture did not first admit a finite large interval");
            }
        }
        const auto before = clock.snapshot();
        for (int attempt = 0; attempt < 2; ++attempt) {
            const auto rejected = clock.advance(largest);
            if (!pausedWithoutPublication(clock, rejected, before)) {
                return fail(accumulatedOverflow
                    ? "accumulation overflow published a partial timing transaction"
                    : "finite-endpoint subtraction overflow published timing");
            }
        }

        // A poisoned/replaced origin would reject these recovery samples or
        // give the wrong delta. Inspect behavior through the public API only.
        const double recoveryTime = accumulatedOverflow ? 0.02 : -largest / 2.0;
        const auto recovered = clock.advance(recoveryTime);
        if (accumulatedOverflow) {
            if (!near(recovered.rulesDeltaSeconds, 0.02f) ||
                !near(recovered.continuousSampleDeltaSeconds, 0.02f) ||
                recovered.kinematicContinuityBroken ||
                clock.snapshot().sourceElapsedSeconds != largest ||
                clock.snapshot().skippedSourceSeconds != largest ||
                !near(static_cast<float>(clock.snapshot().rulesElapsedSeconds), 0.12f)) {
                return fail("accumulation rejection changed the last accepted origin or totals");
            }
        } else if (!near(recovered.rulesDeltaSeconds, 0.1f) ||
                   recovered.continuousSampleDeltaSeconds != 0.0f ||
                   !recovered.kinematicContinuityBroken ||
                   clock.snapshot().sourceElapsedSeconds != largest / 2.0 ||
                   clock.snapshot().skippedSourceSeconds != largest / 2.0 ||
                   clock.snapshot().rulesElapsedSeconds != mdojo::SimulationClock::kMaxStepSeconds) {
            return fail("subtraction rejection changed the last accepted origin or totals");
        }
    }
    return true;
}

}  // namespace

int main() {
    if (!checkNormalAndBoundedSteps()) return 1;
    if (!checkInvalidOrReverseTimeCannotRegressDuration()) return 1;
    if (!checkInvalidInputCannotSeedClock()) return 1;
    if (!checkFiniteArithmeticRejectionPreservesOrigin()) return 1;
    std::printf("simulation clock contract ok\n");
    return 0;
}
