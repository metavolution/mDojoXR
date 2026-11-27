// Exercise the public origin/binding contracts without OpenXR, Vulkan or a loader.
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <limits>

#include "mgfx/vk/XRReferenceSpaceContinuity.h"
#include "xr/RebindableXRTrackingSource.h"

namespace {

int checks = 0;
int failures = 0;

void expect(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

using mgfx::vk::XRReferenceSpaceContinuity;
using namespace mdojo;

void checkEffectiveTime() {
    XRReferenceSpaceContinuity origin;
    origin.observe(0);
    expect(origin.generation() == 0, "an empty schedule must not reset history");
    origin.schedule(10);
    origin.observe(9);
    expect(origin.generation() == 0, "an announcement must not take effect early");
    origin.observe(10);
    expect(origin.generation() == 1, "the exact deadline must reset history");
    origin.observe(10);
    origin.observe(11);
    expect(origin.generation() == 1, "a consumed deadline must not repeat");

    // XrTime is signed; the policy compares times without subtracting them.
    XRReferenceSpaceContinuity extremes;
    extremes.schedule(std::numeric_limits<std::int64_t>::min());
    extremes.schedule(std::numeric_limits<std::int64_t>::max());
    extremes.observe(std::numeric_limits<std::int64_t>::min());
    expect(extremes.generation() == 1, "the minimum signed deadline must be usable");
    extremes.observe(std::numeric_limits<std::int64_t>::max() - 1);
    expect(extremes.generation() == 1, "the maximum signed deadline must not fire early");
    extremes.observe(std::numeric_limits<std::int64_t>::max());
    expect(extremes.generation() == 2, "the maximum signed deadline must be usable");
}

void checkUnorderedAndDuplicateDeadlines() {
    XRReferenceSpaceContinuity origin;
    for (std::int64_t time : {30, 10, 20, 20, 90}) origin.schedule(time);
    origin.observe(9);
    expect(origin.generation() == 0, "unordered events must retain the earliest deadline");
    origin.observe(20);
    expect(origin.generation() == 1, "crossing several deadlines needs one reset");
    origin.observe(20);
    origin.observe(29);
    expect(origin.generation() == 1, "duplicates must not add resets");
    origin.observe(30);
    expect(origin.generation() == 2, "a future deadline must survive pending compaction");
    origin.observe(100);
    expect(origin.generation() == 3, "sampling after a deadline must still consume it");
    origin.observe(101);
    expect(origin.generation() == 3, "all consumed deadlines must leave a stable origin");

    XRReferenceSpaceContinuity full;
    for (std::int64_t time = 10; time <= 80; time += 10) full.schedule(time);
    full.schedule(80);
    full.observe(10);
    full.observe(10);
    expect(full.generation() == 1, "a duplicate at capacity must not trigger overflow");
    full.schedule(90); // The consumed slot is available again.
    full.observe(20);
    full.observe(20);
    expect(full.generation() == 2, "consuming deadlines must free exact-mode capacity");
    full.observe(90);
    expect(full.generation() == 3, "all remaining exact deadlines can cross together");
}

void checkConservativeOverflow() {
    XRReferenceSpaceContinuity origin;
    for (std::int64_t time : {90, 10, 80, 20, 70, 30, 60, 40, 50}) {
        origin.schedule(time);
    }
    origin.observe(9);
    expect(origin.generation() == 0, "overflow must not reset before the pending range");
    origin.observe(10);
    origin.observe(11);
    origin.observe(89);
    expect(origin.generation() == 3, "overflow must conservatively break every sampled interval");
    origin.observe(90);
    expect(origin.generation() == 4, "overflow must include its final boundary");
    origin.observe(90);
    origin.observe(100);
    expect(origin.generation() == 4, "overflow must end after its final crossing");
    origin.schedule(200);
    origin.observe(199);
    expect(origin.generation() == 4, "exact scheduling must resume without early resets");
    origin.observe(200);
    origin.observe(200);
    expect(origin.generation() == 5, "post-overflow exact deadlines must fire once");

    XRReferenceSpaceContinuity extended;
    for (std::int64_t time = 10; time <= 90; time += 10) extended.schedule(time);
    extended.schedule(-10);
    extended.schedule(120);
    extended.observe(-11);
    expect(extended.generation() == 0, "extended overflow must retain its new lower bound");
    extended.observe(-10);
    extended.observe(90);
    extended.observe(119);
    expect(extended.generation() == 3, "new events must extend both overflow bounds");
    extended.observe(120);
    extended.observe(121);
    expect(extended.generation() == 4, "extended overflow must end at the new upper bound");
}

class ScheduledSource final : public XRTrackingSource {
public:
    OpenXRSampleResult sample(XRSample& out) override {
        ++calls;
        out = payload;
        out.sourceTimestampNs = sampleTime;
        if (result.sampled()) origin.observe(sampleTime);
        return result;
    }

    std::uint64_t continuityGeneration() const noexcept override {
        ++generationQueries;
        return origin.generation();
    }

    XRReferenceSpaceContinuity origin;
    XRSample payload;
    std::int64_t sampleTime = 0;
    OpenXRSampleResult result{OpenXRSampleStatus::Sampled, OpenXRFailureStage::None, 0};
    int calls = 0;
    mutable int generationQueries = 0;
};

void checkBorrowedIdentity() {
    ScheduledSource source;
    RebindableXRTrackingSource binding;
    XRSample out;
    out.headTracked = true;
    out.sourceTimestampNs = 123;
    auto result = binding.sample(out);
    expect(!binding.bound() && binding.continuityGeneration() == 0,
           "an empty binding must not invent an acquisition identity");
    expect(result.status == OpenXRSampleStatus::TemporarilyUnavailable &&
               result.failureStage == OpenXRFailureStage::None && result.nativeResult == 0 &&
               !out.headTracked && out.sourceTimestampNs == 0,
           "unbound sampling must return unavailable and clear stale observation");

    binding.bind(source);
    const auto first = binding.continuityGeneration();
    expect(binding.bound() && first != 0, "binding must publish a replacement identity");
    const int queries = source.generationQueries;
    binding.bind(source);
    expect(binding.continuityGeneration() == first && source.generationQueries == queries,
           "repeated binding of the same source must be a no-op");

    binding.unbind();
    result = binding.sample(out);
    expect(result.status == OpenXRSampleStatus::TemporarilyUnavailable && source.calls == 0 &&
               binding.continuityGeneration() == first,
           "unbinding must stop source reads without inventing a successful sample");
    binding.bind(source);
    const auto rebound = binding.continuityGeneration();
    expect(rebound != first, "rebinding the same address after unbind must change identity");

    ScheduledSource replacement; // Both sources have underlying identity zero.
    binding.bind(replacement);
    const auto replaced = binding.continuityGeneration();
    expect(replaced != rebound && source.origin.generation() == replacement.origin.generation(),
           "equal source-local counters must not hide replacement");
    binding.sample(out);
    expect(binding.continuityGeneration() == replaced && replacement.calls == 1 && source.calls == 0,
           "only the newly bound source may be sampled");
}

void checkOnlySuccessfulSamplesAdoptIdentity() {
    ScheduledSource source;
    RebindableXRTrackingSource binding(source);
    XRSample out;
    for (auto status : {OpenXRSampleStatus::TemporarilyUnavailable,
                        OpenXRSampleStatus::Failure, OpenXRSampleStatus::SessionEnded}) {
        const auto before = binding.continuityGeneration();
        // Advance the provider independently to prove that the adapter gates
        // adoption on sample status, even if a provider already has a new value.
        source.origin.schedule(++source.sampleTime);
        source.origin.observe(source.sampleTime);
        const int queries = source.generationQueries;
        source.result = {status, OpenXRFailureStage::LocateRightHand, -42};
        const auto rejected = binding.sample(out);
        expect(rejected.status == status && rejected.failureStage == OpenXRFailureStage::LocateRightHand &&
                   rejected.nativeResult == -42, "binding must preserve the provider's typed outcome");
        expect(binding.continuityGeneration() == before && source.generationQueries == queries,
               "non-samples must not query or adopt provider identity");
        source.result = {OpenXRSampleStatus::Sampled, OpenXRFailureStage::None, 0};
        expect(binding.sample(out).sampled() && binding.continuityGeneration() != before,
               "a successful retry must publish the deferred provider identity");
        const auto accepted = binding.continuityGeneration();
        binding.sample(out);
        expect(binding.continuityGeneration() == accepted, "stable successful samples must not reset history");
    }
}

void checkDeadlineThroughBinding() {
    ScheduledSource source;
    source.payload.headTracked = source.payload.rightTracked = true;
    source.payload.head.position[1] = 1.6f;
    source.payload.rightState.trigger = 0.75f;
    source.payload.rightState.buttons = ControllerButton::Secondary;
    source.payload.rightSecondaryAvailable = true;
    RebindableXRTrackingSource binding(source);
    const auto initial = binding.continuityGeneration();
    source.origin.schedule(100);
    source.sampleTime = 99;
    XRSample out;
    binding.sample(out);
    expect(binding.continuityGeneration() == initial, "future native deadlines must not leak through binding");
    source.sampleTime = 100;
    source.result = {OpenXRSampleStatus::Failure, OpenXRFailureStage::ReadTrigger, -7};
    binding.sample(out);
    expect(source.origin.generation() == 0 && binding.continuityGeneration() == initial,
           "a failed provider read must leave the pending deadline unconsumed");
    source.sampleTime = 101;
    source.result = {OpenXRSampleStatus::Sampled, OpenXRFailureStage::None, 0};
    expect(binding.sample(out).sampled() && binding.continuityGeneration() != initial,
           "the first successful read beyond a deadline must reach the stable binding");
    expect(out.sourceTimestampNs == 101 && out.headTracked && out.head.position[1] == 1.6f &&
               out.rightTracked && out.rightState.trigger == 0.75f && out.rightSecondaryAvailable &&
               out.rightState.buttons == ControllerButton::Secondary,
           "identity projection must preserve source timestamp, poses and input evidence");
    const auto after = binding.continuityGeneration();
    binding.bind(source);
    binding.sample(out);
    expect(binding.continuityGeneration() == after, "same-source bind/sample must not replay a consumed boundary");
}

} // namespace

int main() {
    checkEffectiveTime();
    checkUnorderedAndDuplicateDeadlines();
    checkConservativeOverflow();
    checkBorrowedIdentity();
    checkOnlySuccessfulSamplesAdoptIdentity();
    checkDeadlineThroughBinding();
    std::printf("XR reference-space continuity contract: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
