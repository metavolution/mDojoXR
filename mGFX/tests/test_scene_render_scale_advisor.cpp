#include "mgfx/SceneRenderScaleAdvisor.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {
using Advisor = mgfx::SceneRenderScaleAdvisor;
using Sample = mgfx::RenderFrameGpuTelemetry;

void check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "line " << line << ": " << expression << '\n';
        std::exit(1);
    }
}
#define CHECK(expression) check((expression), #expression, __LINE__)

bool isScale(std::optional<float> advice, float expected) {
    return advice && std::abs(*advice - expected) < 0.00001f;
}

Advisor::Config config() {
    Advisor::Config c;
    c.targetMilliseconds = 10.0;
    c.minScale = 0.5f;
    c.maxScale = 1.0f;
    c.scaleStep = 0.2f;
    c.samplesPerWindow = 2;
    c.recoveryWindows = 2;
    c.cooldownSamples = 0;
    return c;
}

Sample sample(std::uint64_t serial, double milliseconds, std::uint64_t generation = 1) {
    Sample s;
    s.sampled = true;
    s.submissionSerial = serial;
    s.targetGeneration = generation;
    s.viewCount = 2;
    s.viewPixelCounts = {100, 100};
    s.graphMilliseconds = milliseconds;
    return s;
}

void testConfig() {
    auto expectInvalid = [](const Advisor::Config& c) {
        bool threw = false;
        try { Advisor advisor(c); } catch (const std::invalid_argument&) { threw = true; }
        CHECK(threw);
    };
    auto c = config(); c.targetMilliseconds = 0; expectInvalid(c);
    c = config(); c.targetMilliseconds = std::numeric_limits<double>::infinity(); expectInvalid(c);
    c = config(); c.targetMilliseconds = std::numeric_limits<double>::quiet_NaN(); expectInvalid(c);
    c = config(); c.minScale = 0.24f; expectInvalid(c);
    c = config(); c.maxScale = 1.01f; expectInvalid(c);
    c = config(); c.minScale = c.maxScale; expectInvalid(c);
    c = config(); c.minScale = std::numeric_limits<float>::quiet_NaN(); expectInvalid(c);
    c = config(); c.maxScale = std::numeric_limits<float>::infinity(); expectInvalid(c);
    c = config(); c.scaleStep = 0; expectInvalid(c);
    c = config(); c.scaleStep = 0.6f; expectInvalid(c);
    c = config(); c.scaleStep = std::numeric_limits<float>::quiet_NaN(); expectInvalid(c);
    c = config(); c.samplesPerWindow = 0; expectInvalid(c);
    c = config(); c.recoveryWindows = 0; expectInvalid(c);
}

void testWindowsAndBounds() {
    Advisor a(config());
    auto spike = sample(1, 20); spike.totalPassMilliseconds = 1000;
    CHECK(!a.observe(spike, 1, 0.8f));
    CHECK(!a.observe(sample(2, 1), 1, 0.8f)); // mean 10.5, not above 105%
    CHECK(!a.observe(sample(3, 12), 1, 0.8f));
    CHECK(isScale(a.observe(sample(4, 12), 1, 0.8f), 0.6f));
    CHECK(!a.observe(sample(5, 8), 1, 0.8f));
    CHECK(!a.observe(sample(6, 8), 1, 0.8f)); // first recovery window
    CHECK(!a.observe(sample(7, 10), 1, 0.8f));
    CHECK(!a.observe(sample(8, 10), 1, 0.8f)); // deadband breaks recovery
    CHECK(!a.observe(sample(9, 8), 1, 0.8f));
    CHECK(!a.observe(sample(10, 8), 1, 0.8f));
    CHECK(!a.observe(sample(11, 8), 1, 0.8f));
    CHECK(isScale(a.observe(sample(12, 8), 1, 0.8f), 1.0f));

    auto c = config(); c.samplesPerWindow = 1; c.recoveryWindows = 1;
    Advisor bounds(c);
    CHECK(isScale(bounds.observe(sample(1, 20), 1, 0.55f), 0.5f));
    Advisor atMin(c);
    CHECK(!atMin.observe(sample(1, 20), 1, 0.5f));
    Advisor upper(c);
    CHECK(isScale(upper.observe(sample(1, 1), 1, 0.9f), 1.0f));
    Advisor atMax(c);
    CHECK(!atMax.observe(sample(1, 1), 1, 1.0f));
}

void testCooldownAndSerials() {
    auto c = config(); c.samplesPerWindow = 1; c.cooldownSamples = 2;
    Advisor a(c);
    CHECK(isScale(a.observe(sample(10, 20), 1, 0.8f), 0.6f));
    CHECK(!a.observe(sample(10, 20), 1, 0.8f)); // duplicate
    CHECK(!a.observe(sample(9, 20), 1, 0.8f)); // out of order
    CHECK(!a.observe(sample(0, 20), 1, 0.8f));
    auto invalid = sample(11, 20); invalid.truncated = true;
    CHECK(!a.observe(invalid, 1, 0.8f));
    CHECK(!a.observe(sample(12, 20), 1, 0.8f));
    CHECK(!a.observe(sample(12, 20), 1, 0.8f));
    CHECK(!a.observe(sample(13, 20), 1, 0.8f));
    CHECK(isScale(a.observe(sample(14, 20), 1, 0.8f), 0.6f));
    a.reset();
    CHECK(isScale(a.observe(sample(1, 20), 1, 0.8f), 0.6f));
}

void testInvalidSamples() {
    auto invalidClears = [](Sample bad) {
        Advisor a(config());
        CHECK(!a.observe(sample(1, 20), 1, 0.8f));
        CHECK(!a.observe(bad, 1, 0.8f));
        CHECK(!a.observe(sample(3, 20), 1, 0.8f));
        CHECK(isScale(a.observe(sample(4, 20), 1, 0.8f), 0.6f));
    };
    auto bad = sample(2, 20); bad.sampled = false; invalidClears(bad);
    bad = sample(0, 20); invalidClears(bad);
    bad = sample(2, 20); bad.truncated = true; invalidClears(bad);
    bad = sample(2, 20, 2); invalidClears(bad);
    bad = sample(2, 20); bad.viewCount = 0; invalidClears(bad);
    bad = sample(2, 20); bad.viewCount = mgfx::PresentationResourceKey::kMaxViews + 1; invalidClears(bad);
    bad = sample(2, 20); bad.viewPixelCounts[1] = 0; invalidClears(bad);
    bad = sample(2, 0); invalidClears(bad);
    bad = sample(2, -1); invalidClears(bad);
    bad = sample(2, std::numeric_limits<double>::infinity()); invalidClears(bad);
    bad = sample(2, std::numeric_limits<double>::quiet_NaN()); invalidClears(bad);
}

void testTransitionSamples() {
    auto c = config(); c.samplesPerWindow = 1;
    Advisor a(c);
    CHECK(isScale(a.observe(sample(1, 20), 1, 0.8f), 0.6f));
    CHECK(!a.observe(sample(2, 20, 2), 2, 0.8f));
    CHECK(!a.observe(sample(2, 20, 2), 2, 0.8f));
    CHECK(isScale(a.observe(sample(3, 20, 2), 2, 0.8f), 0.6f));
    CHECK(!a.observe(sample(4, 20, 2), 2, 0.7f));
    CHECK(!a.observe(sample(4, 20, 2), 2, 0.7f));
    CHECK(isScale(a.observe(sample(5, 20, 2), 2, 0.7f), 0.5f));

    Advisor cached(c);
    auto incomplete = sample(1, 20); incomplete.sampled = false;
    CHECK(!cached.observe(incomplete, 1, 0.8f));
    CHECK(!cached.observe(sample(1, 20), 1, 0.8f));
    CHECK(isScale(cached.observe(sample(2, 20), 1, 0.8f), 0.6f));

    c.cooldownSamples = 2;
    Advisor changed(c);
    CHECK(!changed.observe(sample(1, 10), 1, 0.8f));
    CHECK(!changed.observe(sample(2, 20), 1, 0.7f)); // transition is discarded
    CHECK(!changed.observe(sample(3, 20), 1, 0.7f));
    CHECK(!changed.observe(sample(3, 20), 1, 0.7f)); // duplicate cannot spend cooldown
    CHECK(!changed.observe(sample(4, 20), 1, 0.7f));
    CHECK(isScale(changed.observe(sample(5, 20), 1, 0.7f), 0.5f));
}

void testStateChangesAndSuspension() {
    Advisor a(config());
    CHECK(!a.observe(sample(1, 20), 1, 0.8f));
    CHECK(!a.observe(sample(1, 20), 1, 0.8f, true)); // duplicate still suspends
    CHECK(!a.observe(sample(2, 20), 1, 0.8f));
    CHECK(isScale(a.observe(sample(3, 20), 1, 0.8f), 0.6f));
    CHECK(!a.observe(sample(4, 20), 1, 0.8f, true));
    CHECK(!a.observe(sample(4, 20), 1, 0.8f)); // suspended sample stays consumed
    CHECK(!a.observe(sample(5, 20), 1, 0.8f));
    CHECK(isScale(a.observe(sample(6, 20), 1, 0.8f), 0.6f));

    CHECK(!a.observe(sample(7, 20), 1, 0.8f));
    CHECK(!a.observe(sample(7, 20, 2), 2, 0.8f)); // generation change clears evidence
    CHECK(!a.observe(sample(8, 20, 2), 2, 0.8f));
    CHECK(isScale(a.observe(sample(9, 20, 2), 2, 0.8f), 0.6f));
    CHECK(!a.observe(sample(10, 20, 2), 2, 0.8f));
    CHECK(!a.observe(sample(10, 20, 2), 2, 0.7f)); // scale change independently clears
    CHECK(!a.observe(sample(11, 20, 2), 2, 0.7f));
    CHECK(isScale(a.observe(sample(12, 20, 2), 2, 0.7f), 0.5f));
    CHECK(!a.observe(sample(13, 20, 2), 0, 0.7f));
    CHECK(!a.observe(sample(13, 20, 2), 2, 0.7f));
    CHECK(!a.observe(sample(14, 20, 2), 2, 0.7f));
    CHECK(isScale(a.observe(sample(15, 20, 2), 2, 0.7f), 0.5f));
    CHECK(!a.observe(sample(16, 20, 2), 2, 0.49f));
    CHECK(!a.observe(sample(16, 20, 2), 2, 0.7f));
    CHECK(!a.observe(sample(17, 20, 2), 2, 0.7f));
    CHECK(isScale(a.observe(sample(18, 20, 2), 2, 0.7f), 0.5f));
}

void testSubmissionCutoffTransitions() {
    auto c = config(); c.cooldownSamples = 2;
    auto transition = [&c](bool changeGeneration) {
        Advisor a(c);
        CHECK(!a.observe(sample(1, 20), 1, 0.8f, false, 1));
        CHECK(!a.observe(sample(2, 20), 1, 0.8f, false, 2)); // partial window
        const std::uint64_t generation = changeGeneration ? 2 : 1;
        const float scale = changeGeneration ? 0.8f : 0.7f;
        CHECK(!a.observe(sample(2, 20), generation, scale, false, 6));
        // Accepted before the transition was observed, despite later completion.
        for (std::uint64_t serial = 3; serial <= 6; ++serial) {
            CHECK(!a.observe(sample(serial, 20, generation), generation, scale, false, 6));
        }
        CHECK(!a.observe(sample(7, 20, generation), generation, scale, false, 7));
        CHECK(!a.observe(sample(7, 20, generation), generation, scale, false, 7));
        CHECK(!a.observe(sample(8, 20, generation), generation, scale, false, 8));
        CHECK(!a.observe(sample(9, 20, generation), generation, scale, false, 9));
        CHECK(isScale(a.observe(sample(10, 20, generation), generation, scale, false, 10),
                      changeGeneration ? 0.6f : 0.5f));
    };
    transition(false); // same generation, changed scale
    transition(true);  // unchanged scale, changed generation
}

void testSubmissionBoundaryValidation() {
    Advisor future(config());
    CHECK(!future.observe(sample(1, 20), 1, 0.8f, false, 1));
    CHECK(!future.observe(sample(2, 20), 1, 0.8f, false, 2));
    CHECK(!future.observe(sample(999, 20), 1, 0.8f, false, 12));
    CHECK(!future.observe(sample(3, 20), 1, 0.8f, false, 12)); // recovery rebases
    CHECK(!future.observe(sample(12, 20), 1, 0.8f, false, 12));
    CHECK(!future.observe(sample(13, 20), 1, 0.8f, false, 13));
    CHECK(isScale(future.observe(sample(14, 20), 1, 0.8f, false, 14), 0.6f));

    Advisor regression(config());
    CHECK(!regression.observe(sample(1, 20), 1, 0.8f, false, 10));
    CHECK(!regression.observe(sample(2, 20), 1, 0.8f)); // boundary omitted
    CHECK(!regression.observe(sample(3, 20), 1, 0.8f)); // partial window
    CHECK(!regression.observe(sample(4, 20), 1, 0.8f, false, 9));
    CHECK(!regression.observe(sample(5, 20, 2), 2, 0.8f, false, 9));
    CHECK(!regression.observe(sample(5, 20, 2), 2, 0.8f, false, 10));
    CHECK(!regression.observe(sample(10, 20, 2), 2, 0.8f, false, 10));
    CHECK(!regression.observe(sample(11, 20, 2), 2, 0.8f, false, 11));
    CHECK(isScale(regression.observe(sample(12, 20, 2), 2, 0.8f, false, 12), 0.6f));

    regression.reset(); // a new renderer may use a lower serial domain
    CHECK(!regression.observe(sample(1, 20), 1, 0.8f, false, 1));
    CHECK(!regression.observe(sample(2, 20), 1, 0.8f, false, 2));
    CHECK(isScale(regression.observe(sample(3, 20), 1, 0.8f, false, 3), 0.6f));
}

void testBoundaryAvailabilityChanges() {
    Advisor a(config());
    CHECK(!a.observe(sample(1, 20), 1, 0.8f, false, 1));
    CHECK(!a.observe(sample(2, 20), 1, 0.8f, false, 2)); // partial window
    CHECK(!a.observe(sample(3, 20), 1, 0.8f)); // disable boundary
    CHECK(!a.observe(sample(4, 20), 1, 0.8f)); // new partial window
    CHECK(!a.observe(sample(5, 20), 1, 0.8f, false, 5)); // enable boundary
    CHECK(!a.observe(sample(6, 20), 1, 0.8f, false, 6));
    CHECK(isScale(a.observe(sample(7, 20), 1, 0.8f, false, 7), 0.6f));
}

void testBoundaryRecovery() {
    auto c = config(); c.cooldownSamples = 2;
    // Exercise suspension, invalid generation, and invalid scale independently.
    auto recover = [&c](int excludedContext) {
        Advisor a(c);
        CHECK(!a.observe(sample(1, 20), 1, 0.8f, false, 1));
        CHECK(!a.observe(sample(2, 20), 1, 0.8f, false, 2)); // partial window
        const bool suspended = excludedContext == 0;
        const std::uint64_t generation = excludedContext == 1 ? 0 : 1;
        const float scale = excludedContext == 2 ? 0.49f : 0.8f;
        CHECK(!a.observe(sample(3, 20), generation, scale, suspended, 4));
        CHECK(!a.observe(sample(4, 20), generation, scale, suspended, 6));
        CHECK(!a.observe(sample(5, 20), 1, 0.8f, false, 6)); // recovery cutoff
        CHECK(!a.observe(sample(6, 20), 1, 0.8f, false, 6));
        CHECK(!a.observe(sample(7, 20), 1, 0.8f, false, 7));
        CHECK(!a.observe(sample(8, 20), 1, 0.8f, false, 8));
        CHECK(!a.observe(sample(9, 20), 1, 0.8f, false, 9));
        CHECK(isScale(a.observe(sample(10, 20), 1, 0.8f, false, 10), 0.6f));
    };
    recover(0);
    recover(1);
    recover(2);
}

void testObservationWindows() {
    using Status = Advisor::Status;
    auto c = config(); c.cooldownSamples = 2;
    Advisor a(c);
    auto checkSnapshot = [&a](Status status, std::uint32_t samples,
                              std::uint32_t cooldown, std::uint32_t recovery,
                              std::optional<double> mean, std::optional<float> advice) {
        const auto& o = a.lastObservation();
        CHECK(o.status == status);
        CHECK(o.samplesInWindow == samples);
        CHECK(o.cooldownRemaining == cooldown);
        CHECK(o.recoveryWindows == recovery);
        CHECK(o.completedWindowMilliseconds.has_value() == mean.has_value());
        if (mean) CHECK(std::abs(*o.completedWindowMilliseconds - *mean) < 0.00001);
        CHECK(o.recommendedScale == advice);
    };
    checkSnapshot(Status::AwaitingSample, 0, 0, 0, {}, {});
    auto advice = a.observe(sample(1, 14), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::Collecting, 1, 0, 0, {}, advice);
    advice = a.observe(sample(2, 10), 1, 0.8f);
    CHECK(isScale(advice, 0.6f));
    checkSnapshot(Status::ScaleDown, 0, 2, 0, 12.0, advice);
    advice = a.observe(sample(3, 20), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::Cooldown, 0, 1, 0, {}, advice);
    advice = a.observe(sample(4, 20), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::Cooldown, 0, 0, 0, {}, advice);
    advice = a.observe(sample(5, 9), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::Collecting, 1, 0, 0, {}, advice);
    advice = a.observe(sample(6, 11), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::WithinBudget, 0, 0, 0, 10.0, advice);
    advice = a.observe(sample(7, 6), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::Collecting, 1, 0, 0, {}, advice);
    advice = a.observe(sample(8, 8), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::Recovering, 0, 0, 1, 7.0, advice);
    advice = a.observe(sample(9, 8), 1, 0.8f);
    CHECK(!advice);
    checkSnapshot(Status::Collecting, 1, 0, 1, {}, advice);
    advice = a.observe(sample(10, 8), 1, 0.8f);
    CHECK(isScale(advice, 1.0f));
    checkSnapshot(Status::ScaleUp, 0, 2, 0, 8.0, advice);
    a.reset();
    checkSnapshot(Status::AwaitingSample, 0, 0, 0, {}, {});

    c.samplesPerWindow = 1; c.recoveryWindows = 1; c.cooldownSamples = 0;
    Advisor min(c), max(c);
    CHECK(!min.observe(sample(1, 20), 1, 0.5f));
    CHECK(min.lastObservation().status == Status::AtScaleLimit);
    CHECK(min.lastObservation().completedWindowMilliseconds == 20.0);
    CHECK(!min.lastObservation().recommendedScale);
    CHECK(!max.observe(sample(1, 1), 1, 1.0f));
    CHECK(max.lastObservation().status == Status::AtScaleLimit);
    CHECK(max.lastObservation().completedWindowMilliseconds == 1.0);
    CHECK(!max.lastObservation().recommendedScale);
}

void testObservationRejections() {
    using Status = Advisor::Status;
    Advisor a(config());
    auto checkEmpty = [&a](Status status, std::uint32_t samples = 0) {
        const auto& o = a.lastObservation();
        CHECK(o.status == status);
        CHECK(o.samplesInWindow == samples);
        CHECK(o.cooldownRemaining == 0);
        CHECK(o.recoveryWindows == 0);
        CHECK(!o.completedWindowMilliseconds);
        CHECK(!o.recommendedScale);
    };
    CHECK(!a.observe(sample(1, 20), 1, 0.8f, false, 1));
    checkEmpty(Status::ContextChanged);
    CHECK(!a.observe(sample(2, 20), 1, 0.8f, false, 2));
    checkEmpty(Status::Collecting, 1);
    CHECK(!a.observe(sample(2, 20), 1, 0.8f, false, 2));
    checkEmpty(Status::DuplicateSample, 1);
    // A new scale discards all submissions through the boundary.
    CHECK(!a.observe(sample(2, 20), 1, 0.7f, false, 6));
    checkEmpty(Status::ContextChanged);
    CHECK(!a.observe(sample(5, 20), 1, 0.7f, false, 6));
    checkEmpty(Status::BeforeSubmissionCutoff);
    CHECK(!a.observe(sample(7, 20), 1, 0.7f, false, 7));
    checkEmpty(Status::Collecting, 1);
    CHECK(!a.observe(sample(8, 20), 0, 0.7f, false, 8));
    checkEmpty(Status::InvalidContext);
    CHECK(!a.observe(sample(9, 20), 1, 0.7f, false, 9));
    checkEmpty(Status::ContextChanged);
    CHECK(!a.observe(sample(10, 20), 1, 0.7f, true, 10));
    checkEmpty(Status::Suspended);
    CHECK(!a.observe(sample(11, 20), 1, 0.7f, false, 11));
    checkEmpty(Status::ContextChanged);
    CHECK(!a.observe(sample(999, 20), 1, 0.7f, false, 12));
    checkEmpty(Status::InvalidSubmissionBoundary);

    Advisor malformed(config());
    CHECK(!malformed.observe(sample(1, 20), 1, 0.8f));
    auto bad = sample(2, 20); bad.truncated = true;
    CHECK(!malformed.observe(bad, 1, 0.8f));
    CHECK(malformed.lastObservation().status == Status::InvalidSample);
    CHECK(malformed.lastObservation().samplesInWindow == 0);
    bad = sample(3, 20); bad.sampled = false;
    CHECK(!malformed.observe(bad, 1, 0.8f));
    CHECK(malformed.lastObservation().status == Status::AwaitingSample);
    CHECK(!malformed.lastObservation().completedWindowMilliseconds);
    CHECK(!malformed.lastObservation().recommendedScale);
    CHECK(!malformed.observe(sample(0, 20), 1, 0.8f));
    CHECK(malformed.lastObservation().status == Status::AwaitingSample);
}

void testWorkloadChanges() {
    using Status = Advisor::Status;
    auto c = config(); c.cooldownSamples = 2;
    Advisor a(c);
    auto mono = [](std::uint64_t serial, double milliseconds, std::uint64_t inactive = 0) {
        auto s = sample(serial, milliseconds);
        s.viewCount = 1;
        s.viewPixelCounts = {100, inactive};
        return s;
    };
    CHECK(!a.observe(mono(1, 10), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::Collecting);
    CHECK(!a.observe(mono(2, 10, 999), 1, 0.8f)); // inactive eye is irrelevant
    CHECK(a.lastObservation().status == Status::WithinBudget);
    CHECK(!a.observe(mono(3, 20), 1, 0.8f)); // partial window
    CHECK(!a.observe(sample(4, 20), 1, 0.8f)); // mono to stereo
    const auto& changed = a.lastObservation();
    CHECK(changed.status == Status::WorkloadChanged);
    CHECK(changed.samplesInWindow == 0);
    CHECK(changed.recoveryWindows == 0);
    CHECK(changed.cooldownRemaining == 2);
    CHECK(!changed.completedWindowMilliseconds);
    CHECK(!changed.recommendedScale);
    CHECK(!a.observe(sample(5, 20), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::Cooldown);
    CHECK(a.lastObservation().cooldownRemaining == 1);
    CHECK(!a.observe(sample(6, 20), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::Cooldown);
    CHECK(a.lastObservation().cooldownRemaining == 0);
    CHECK(!a.observe(sample(7, 20), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::Collecting);
    CHECK(isScale(a.observe(sample(8, 20), 1, 0.8f), 0.6f));
    CHECK(!a.observe(mono(9, 20), 1, 0.8f)); // stereo to mono
    CHECK(a.lastObservation().status == Status::WorkloadChanged);
    CHECK(a.lastObservation().cooldownRemaining == 2);
    CHECK(!a.observe(mono(10, 20, 42), 1, 0.8f));
    CHECK(!a.observe(mono(11, 20, 17), 1, 0.8f));
    CHECK(!a.observe(mono(12, 20, 0), 1, 0.8f));
    CHECK(isScale(a.observe(mono(13, 20, 1), 1, 0.8f), 0.6f));

    c.samplesPerWindow = 1; c.cooldownSamples = 0;
    Advisor swapped(c);
    auto leftHeavy = sample(1, 10); leftHeavy.viewPixelCounts = {150, 50};
    auto rightHeavy = sample(2, 20); rightHeavy.viewPixelCounts = {50, 150};
    CHECK(!swapped.observe(leftHeavy, 1, 0.8f));
    CHECK(!swapped.observe(rightHeavy, 1, 0.8f)); // same total, different eyes
    CHECK(swapped.lastObservation().status == Status::WorkloadChanged);
    rightHeavy.submissionSerial = 3;
    CHECK(isScale(swapped.observe(rightHeavy, 1, 0.8f), 0.6f));
}

void testWorkloadRecoveryAndDomains() {
    using Status = Advisor::Status;
    Advisor a(config());
    auto mono = [](std::uint64_t serial, double milliseconds, std::uint64_t generation = 1) {
        auto s = sample(serial, milliseconds, generation);
        s.viewCount = 1;
        return s;
    };
    CHECK(!a.observe(mono(1, 8), 1, 0.8f));
    CHECK(!a.observe(mono(2, 8), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::Recovering);
    CHECK(a.lastObservation().recoveryWindows == 1);
    CHECK(!a.observe(mono(3, 8), 1, 0.8f)); // partial second recovery window
    CHECK(!a.observe(sample(4, 8), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::WorkloadChanged);
    CHECK(a.lastObservation().samplesInWindow == 0);
    CHECK(a.lastObservation().recoveryWindows == 0);
    CHECK(!a.observe(sample(5, 8), 1, 0.8f));
    CHECK(!a.observe(sample(6, 8), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::Recovering);
    CHECK(!a.observe(sample(7, 8), 1, 0.8f));
    CHECK(isScale(a.observe(sample(8, 8), 1, 0.8f), 1.0f));

    auto c = config(); c.samplesPerWindow = 1;
    Advisor domains(c);
    CHECK(!domains.observe(mono(1, 10), 1, 0.8f));
    CHECK(!domains.observe(sample(2, 20, 2), 2, 0.8f));
    CHECK(domains.lastObservation().status == Status::ContextChanged);
    CHECK(isScale(domains.observe(sample(3, 20, 2), 2, 0.8f), 0.6f));
    domains.reset();
    CHECK(isScale(domains.observe(mono(1, 20), 1, 0.8f), 0.6f));
}

void testRejectedWorkloadShapes() {
    using Status = Advisor::Status;
    auto c = config(); c.samplesPerWindow = 1;
    Advisor a(c);
    auto mono = [](std::uint64_t serial) {
        auto s = sample(serial, 10); s.viewCount = 1; return s;
    };
    CHECK(!a.observe(mono(1), 1, 0.8f));
    auto bad = sample(2, 10); bad.truncated = true;
    CHECK(!a.observe(bad, 1, 0.8f));
    CHECK(a.lastObservation().status == Status::InvalidSample);
    CHECK(!a.observe(mono(3), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::WithinBudget);
    bad = sample(4, 10); bad.sampled = false;
    CHECK(!a.observe(bad, 1, 0.8f));
    CHECK(a.lastObservation().status == Status::AwaitingSample);
    CHECK(!a.observe(mono(5), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::WithinBudget);
    CHECK(!a.observe(sample(5, 10), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::DuplicateSample);
    CHECK(!a.observe(mono(6), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::WithinBudget);
    CHECK(!a.observe(sample(7, 10), 1, 0.8f, true));
    CHECK(a.lastObservation().status == Status::Suspended);
    CHECK(!a.observe(mono(8), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::WithinBudget);
    CHECK(!a.observe(sample(9, 10), 1, 0.8f));
    CHECK(a.lastObservation().status == Status::WorkloadChanged);

    Advisor boundary(c);
    CHECK(!boundary.observe(mono(1), 1, 0.8f, false, 1));
    CHECK(!boundary.observe(mono(2), 1, 0.8f, false, 2));
    CHECK(!boundary.observe(sample(3, 10, 2), 2, 0.8f, false, 5));
    CHECK(boundary.lastObservation().status == Status::ContextChanged);
    CHECK(!boundary.observe(sample(4, 10, 2), 2, 0.8f, false, 5));
    CHECK(boundary.lastObservation().status == Status::BeforeSubmissionCutoff);
    auto eligible = mono(6); eligible.targetGeneration = 2;
    CHECK(!boundary.observe(eligible, 2, 0.8f, false, 6));
    CHECK(boundary.lastObservation().status == Status::WithinBudget);
    CHECK(!boundary.observe(sample(99, 10, 2), 2, 0.8f, false, 7));
    CHECK(boundary.lastObservation().status == Status::InvalidSubmissionBoundary);
    eligible = mono(7); eligible.targetGeneration = 2;
    CHECK(!boundary.observe(eligible, 2, 0.8f, false, 7));
    CHECK(boundary.lastObservation().status == Status::ContextChanged);
    eligible.submissionSerial = 8;
    CHECK(!boundary.observe(eligible, 2, 0.8f, false, 8));
    CHECK(boundary.lastObservation().status == Status::WithinBudget);
}

void testObservationStatusNames() {
    using Status = Advisor::Status;
    constexpr Status statuses[] = {
        Status::AwaitingSample, Status::InvalidSubmissionBoundary, Status::InvalidContext,
        Status::ContextChanged, Status::Suspended, Status::DuplicateSample,
        Status::BeforeSubmissionCutoff, Status::InvalidSample, Status::Cooldown,
        Status::Collecting, Status::Recovering, Status::WithinBudget, Status::AtScaleLimit,
        Status::ScaleDown, Status::ScaleUp, Status::WorkloadChanged
    };
    CHECK(std::string_view(Advisor::statusName(Status::WorkloadChanged)) == "workload changed");
    static_assert(noexcept(Advisor::statusName(Status::AwaitingSample)));
    static_assert(Advisor::statusName(Status::AwaitingSample)[0] != '\0');
    for (Status status : statuses) {
        CHECK(Advisor::statusName(status) != nullptr);
        CHECK(*Advisor::statusName(status) != '\0');
    }
    const char* unknown = Advisor::statusName(static_cast<Status>(255));
    CHECK(unknown != nullptr);
    CHECK(*unknown != '\0');
    CHECK(std::string_view(unknown) == Advisor::statusName(static_cast<Status>(254)));
}
} // namespace

int main() {
    testConfig();
    testWindowsAndBounds();
    testCooldownAndSerials();
    testInvalidSamples();
    testTransitionSamples();
    testStateChangesAndSuspension();
    testSubmissionCutoffTransitions();
    testSubmissionBoundaryValidation();
    testBoundaryAvailabilityChanges();
    testBoundaryRecovery();
    testObservationWindows();
    testObservationRejections();
    testWorkloadChanges();
    testWorkloadRecoveryAndDomains();
    testRejectedWorkloadShapes();
    testObservationStatusNames();
    std::cout << "scene render scale advisor contract passed\n";
}
