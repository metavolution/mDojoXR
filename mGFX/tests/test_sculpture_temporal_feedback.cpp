#include <cassert>
#include <cstdio>
#include <cmath>
#include <vector>
#include <memory>
#include <iostream>
#include <glm/glm.hpp>

#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureGpuAbi.h"

using namespace epi_sculpt;

static void test_stateless_vs_temporal_feedback() {
    // Baseline stateless
    auto paramsStateless = sculpturePresets()[0].params;
    paramsStateless.temporalFeedbackBlend = 0.0f;
    auto programStateless = std::make_unique<SculptureProgram>(paramsStateless);

    // Stateful with feedback
    auto paramsFeedback = sculpturePresets()[0].params;
    paramsFeedback.temporalFeedbackBlend = 0.75f;
    paramsFeedback.temporalFade = 0.95f;
    auto programFeedback = std::make_unique<SculptureProgram>(paramsFeedback);

    const float dt = 0.0166667f;
    auto snapStateless = std::make_unique<SculptureSnapshot>();
    auto snapFeedback = std::make_unique<SculptureSnapshot>();

    for (int frame = 0; frame < 15; ++frame) {
        *snapStateless = programStateless->evaluateWithCadence(frame * dt, 0.0f, dt);
        *snapFeedback = programFeedback->evaluateWithCadence(frame * dt, 0.0f, dt);
    }

    assert(programFeedback->hasTemporalHistory());

    // After 15 frames of feedback, stateful positions should have evolved differently from stateless
    float maxDiff = 0.0f;
    for (std::size_t i = 0; i < snapFeedback->samples.size(); ++i) {
        const auto& s0 = snapStateless->samples[i];
        const auto& s1 = snapFeedback->samples[i];
        const float diff = std::sqrt((s1.x - s0.x) * (s1.x - s0.x) +
                                     (s1.y - s0.y) * (s1.y - s0.y) +
                                     (s1.z - s0.z) * (s1.z - s0.z));
        maxDiff = std::max(maxDiff, diff);
    }

    assert(maxDiff > 1e-4f);
    std::printf("[PASS] test_stateless_vs_temporal_feedback (MaxDiff=%.6f)\n", maxDiff);
}

static void test_deterministic_epoch_reset() {
    auto params = sculpturePresets()[0].params;
    params.temporalFeedbackBlend = 0.8f;
    params.temporalFade = 0.90f;
    auto program = std::make_unique<SculptureProgram>(params);

    const float dt = 0.0166667f;

    // Run for 10 frames
    for (int frame = 0; frame < 10; ++frame) {
        program->evaluateWithCadence(frame * dt, 0.0f, dt);
    }
    assert(program->hasTemporalHistory());

    // Reset history
    program->resetTemporalHistory();
    assert(!program->hasTemporalHistory());

    // Evaluate frame 0 again from clean state
    auto freshSnap0 = std::make_unique<SculptureSnapshot>(program->evaluateWithCadence(0.0f, 0.0f, dt));

    // Create a new fresh program and compare frame 0
    auto programReference = std::make_unique<SculptureProgram>(params);
    auto refSnap0 = std::make_unique<SculptureSnapshot>(programReference->evaluateWithCadence(0.0f, 0.0f, dt));

    for (std::size_t i = 0; i < freshSnap0->samples.size(); ++i) {
        assert(std::abs(freshSnap0->samples[i].x - refSnap0->samples[i].x) < 1e-6f);
        assert(std::abs(freshSnap0->samples[i].y - refSnap0->samples[i].y) < 1e-6f);
        assert(std::abs(freshSnap0->samples[i].z - refSnap0->samples[i].z) < 1e-6f);
    }

    std::printf("[PASS] test_deterministic_epoch_reset\n");
}

static void test_fixed_timestep_cadence_invariance() {
    auto params = sculpturePresets()[1].params; // Butterfly preset
    params.temporalFeedbackBlend = 0.6f;
    params.temporalFade = 0.96f;
    params.temporalFixedDelta = 0.0166667f; // 60Hz fixed rate

    auto program60Hz = std::make_unique<SculptureProgram>(params);
    auto program30Hz = std::make_unique<SculptureProgram>(params);

    // Run 60Hz simulation: 60 steps of ~16.6667ms (total 1.0s)
    const float dt60 = 0.0166667f;
    auto snap60 = std::make_unique<SculptureSnapshot>();
    for (int i = 0; i < 60; ++i) {
        *snap60 = program60Hz->evaluateWithCadence(i * dt60, 0.0f, dt60);
    }

    // Run 30Hz simulation: 30 steps of ~33.3333ms (total 1.0s)
    const float dt30 = 0.0333334f;
    auto snap30 = std::make_unique<SculptureSnapshot>();
    for (int i = 0; i < 30; ++i) {
        *snap30 = program30Hz->evaluateWithCadence(i * dt30, 0.0f, dt30);
    }

    // Because sub-stepping uses fixed 1/60s steps, both ended at ~60 fixed steps
    float maxDelta = 0.0f;
    for (std::size_t i = 0; i < snap60->samples.size(); ++i) {
        const auto& s60 = snap60->samples[i];
        const auto& s30 = snap30->samples[i];
        const float d = std::sqrt((s60.x - s30.x) * (s60.x - s30.x) +
                                  (s60.y - s30.y) * (s60.y - s30.y) +
                                  (s60.z - s30.z) * (s60.z - s30.z));
        maxDelta = std::max(maxDelta, d);
    }

    assert(maxDelta < 1e-3f);
    std::printf("[PASS] test_fixed_timestep_cadence_invariance (MaxCadenceDelta=%.6f)\n", maxDelta);
}

static void test_energy_stability_under_deep_feedback() {
    auto params = sculpturePresets()[0].params;
    params.temporalFeedbackBlend = 0.95f;
    params.temporalFade = 0.98f;
    auto program = std::make_unique<SculptureProgram>(params);

    const float dt = 0.0166667f;
    for (int frame = 0; frame < 100; ++frame) {
        auto snap = std::make_unique<SculptureSnapshot>(program->evaluateWithCadence(frame * dt, 0.0f, dt));
        for (std::size_t i = 0; i < snap->samples.size(); ++i) {
            const auto& s = snap->samples[i];
            assert(std::isfinite(s.x));
            assert(std::isfinite(s.y));
            assert(std::isfinite(s.z));
            assert(std::abs(s.x) < 50.0f);
            assert(std::abs(s.y) < 50.0f);
            assert(std::abs(s.z) < 50.0f);
        }
    }

    std::printf("[PASS] test_energy_stability_under_deep_feedback (100 frames evaluated)\n");
}

int main() {
    std::printf("=========================================================\n");
    std::printf("Running 3dEpiSculpTMorph Temporal Feedback Invariant Tests\n");
    std::printf("=========================================================\n");

    test_stateless_vs_temporal_feedback();
    test_deterministic_epoch_reset();
    test_fixed_timestep_cadence_invariance();
    test_energy_stability_under_deep_feedback();

    std::printf("=========================================================\n");
    std::printf("All Temporal Feedback tests PASSED successfully!\n");
    std::printf("=========================================================\n");
    return 0;
}
