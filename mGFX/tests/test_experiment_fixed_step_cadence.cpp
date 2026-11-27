#include "ExperimentFixedStepCadence.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using Cadence = epi_sculpt::ExperimentFixedStepCadence;
using namespace std::chrono_literals;
using TimePoint = Cadence::TimePoint;

void check(bool ok, std::string_view message) {
    if (!ok) throw std::runtime_error(std::string(message));
}

struct Observation {
    std::uint32_t offers;
    std::uint32_t callbacks;
    bool operator==(const Observation&) const = default;
};

Observation observe(Cadence& cadence, TimePoint time, float speed = 1.0f,
                    std::uint32_t budget = 8, bool continueBurst = true) {
    std::uint32_t callbacks = 0;
    const auto offers = cadence.offerDue(time, speed, budget, [&] {
        ++callbacks;
        return continueBurst;
    });
    return {offers, callbacks};
}

void invalidInputPreservesCadence() {
    const auto start = TimePoint{} + 10s;
    const std::array invalid{std::numeric_limits<float>::quiet_NaN(),
                             std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity()};
    for (const float speed : invalid) {
        Cadence candidate(100), control(100);
        check(observe(candidate, start, speed) == Observation{0, 0},
              "non-finite input offered work before initialization");
        // If invalid input initialized the clock, this later first offer would
        // have accumulated wall-clock debt instead of matching the control.
        check(observe(candidate, start + 100ms) == observe(control, start + 100ms),
              "non-finite input initialized cadence");
        check(observe(candidate, start + 105ms) == observe(control, start + 105ms),
              "first-use cadence diverged after invalid input");

        Cadence initialized(100), baseline(100);
        check(observe(initialized, start) == observe(baseline, start), "setup mismatch");
        check(observe(initialized, start + 1s, speed) == Observation{0, 0},
              "non-finite input offered work after initialization");
        check(observe(initialized, start + 5ms) == observe(baseline, start + 5ms),
              "non-finite input changed existing deadline");
        check(observe(initialized, start + 10ms) == observe(baseline, start + 10ms),
              "non-finite input changed subsequent due offer");
    }

    Cadence candidate(100), control(100);
    check(observe(candidate, start, 1.0f, 0) == Observation{0, 0},
          "zero budget offered work before initialization");
    check(observe(candidate, start + 100ms) == observe(control, start + 100ms),
          "zero budget initialized cadence");
    check(observe(candidate, start + 1s, 1.0f, 0) == Observation{0, 0},
          "zero budget offered work after initialization");
    check(observe(candidate, start + 105ms) == observe(control, start + 105ms),
          "zero budget changed an existing deadline");
}

void finiteClampsAndConfiguration() {
    check(Cadence(0).nominalHz() == 1 && Cadence(1001).nominalHz() == 1000,
          "nominal rate bounds changed");
    const auto start = TimePoint{} + 10s;
    for (const auto [outside, boundary] : std::array{
             std::pair{-100.0f, 0.05f}, std::pair{100.0f, 20.0f}}) {
        Cadence candidate(100), control(100);
        for (auto offset : {0ms, 1ms, 20ms, 199ms, 201ms, 500ms}) {
            check(observe(candidate, start + offset, outside)
                      == observe(control, start + offset, boundary),
                  "finite speed clamp changed cadence");
        }
    }
    Cadence cadence(100);
    check(observe(cadence, start) == Observation{1, 1}, "first offer missing");
    cadence.configure(0);
    check(cadence.nominalHz() == 1, "configure did not clamp nominal rate");
    check(observe(cadence, start + 100ms) == Observation{1, 1},
          "configure did not reset cadence initialization");
    check(observe(cadence, start + 200ms) == Observation{0, 0},
          "configured period did not apply");
}

void backlogAndBackpressure() {
    const auto start = TimePoint{} + 10s;
    Cadence bounded(100);
    check(observe(bounded, start) == Observation{1, 1}, "initial offer missing");
    check(observe(bounded, start + 100ms, 1.0f, 3) == Observation{3, 3},
          "catch-up burst exceeded or missed its budget");
    check(observe(bounded, start + 100ms) == Observation{0, 0},
          "budget exhaustion retained stale debt");
    check(observe(bounded, start + 110ms) == Observation{1, 1},
          "cadence did not resume after dropping debt");

    Cadence blocked(100);
    observe(blocked, start);
    // A false callback stops more offers. It does not represent a mathematical
    // acceptance result; the producer owns that separate decision.
    check(observe(blocked, start + 25ms, 1.0f, 8, false) == Observation{1, 1},
          "blocked callback did not stop burst");
    check(observe(blocked, start + 25ms) == Observation{0, 0},
          "blocked burst retained stale debt");
    check(observe(blocked, start + 35ms) == Observation{1, 1},
          "blocked cadence did not resume at next deadline");

    Cadence stalled(100);
    observe(stalled, start);
    check(observe(stalled, start + 1s) == Observation{2, 2},
          "severe stall did not bound stale opportunities");
    check(observe(stalled, start + 1s) == Observation{0, 0},
          "severe-stall debt remained due");
}

void independentCadencesAndPause() {
    const auto start = TimePoint{} + 10s;
    Cadence primary(100), companion(100), control(100);
    check(observe(companion, start) == observe(control, start), "companion setup mismatch");
    observe(primary, start);
    observe(primary, start + 100ms, 1.0f, 1, false);
    primary.synchronize(start + 5s);
    check(observe(companion, start + 10ms) == observe(control, start + 10ms),
          "primary activity changed companion deadline");
    check(observe(primary, start + 5s) == Observation{1, 1}, "resume after synchronize missing");
    check(observe(primary, start + 5001ms) == Observation{0, 0},
          "pause accumulated overdue offers");
}
} // namespace

int main() {
    try {
        invalidInputPreservesCadence();
        finiteClampsAndConfiguration();
        backlogAndBackpressure();
        independentCadencesAndPause();
        std::cout << "Experiment fixed-step cadence checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Experiment fixed-step cadence: " << error.what() << '\n';
        return 1;
    }
}
