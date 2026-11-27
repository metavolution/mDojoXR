#include "epi/pipeline/pipeline.hpp"
#include "epi/core/reduction_types.hpp"

#include <cassert>
#include <cmath>
#include <iostream>

namespace {

void test_rendertarget_sampling_and_wrapping() {
    std::cout << "[TestPipeline] Testing RenderTarget sampling and domain reduction wrapping..." << std::endl;

    epi::RenderTargetf target(64, 64);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            target.at(x, y) = {
                static_cast<float>(x) / 63.0f,
                static_cast<float>(y) / 63.0f,
                0.5f,
                1.0f
            };
        }
    }

    // Direct sample at center [0.5, 0.5]
    epi::RGBAf center = target.sample(0.5f, 0.5f);
    assert(std::abs(center.r - 0.5f) < 0.02f);
    assert(std::abs(center.g - 0.5f) < 0.02f);

    // Clip-space sample at center [0.0, 0.0]
    epi::RGBAf clipCenter = target.sample_clip({0.0f, 0.0f});
    assert(std::abs(clipCenter.r - 0.5f) < 0.02f);

    // Domain reduction wrapping: Torus wrapping outside [-1, 1]
    // z = 2.0 wraps to 0.0 in Torus reduction
    epi::RGBAf torusWrap = target.sample_wrapped({2.0f, 0.0f}, epi::ReductionType::Torus);
    assert(std::abs(torusWrap.r - 0.5f) < 0.02f);

    // Grid (mirror) wrapping
    epi::RGBAf gridWrap = target.sample_wrapped({1.5f, 0.0f}, epi::ReductionType::Grid);
    assert(std::abs(gridWrap.r - 0.5f) < 0.05f);

    // Clamp wrapping
    epi::RGBAf clampWrap = target.sample_wrapped({5.0f, 0.0f}, epi::ReductionType::Clamp);
    assert(std::abs(clampWrap.r - 1.0f) < 0.02f);

    // 1x1 safety check
    epi::RenderTargetf tiny(1, 1);
    tiny.at(0, 0) = {0.8f, 0.4f, 0.2f, 1.0f};
    epi::RGBAf tinySample = tiny.sample(0.5f, 0.5f);
    assert(std::abs(tinySample.r - 0.8f) < 1e-5f);

    std::cout << "  [PASS] RenderTarget sampling and domain reductions verified." << std::endl;
}

void test_pipeline_stage_masking_and_execution() {
    std::cout << "[TestPipeline] Testing Pipeline multi-stage execution and stage masking..." << std::endl;

    epi::Pipeline pipe(32, 32);

    int seed0Count = 0;
    int seed1Count = 0;
    int mainCount = 0;
    int postCount = 0;

    pipe.set_seed_kernel(epi::Stage::Seed0, [&](epi::Complexf z, float t) -> epi::RGBAf {
        seed0Count++;
        return {1.0f, 0.0f, 0.0f, 0.5f};
    });

    pipe.set_seed_kernel(epi::Stage::Seed1, [&](epi::Complexf z, float t) -> epi::RGBAf {
        seed1Count++;
        return {0.0f, 1.0f, 0.0f, 0.5f};
    });

    pipe.set_main_kernel([&](epi::Complexf z, float t, const epi::RenderTargetf& prev) -> epi::RGBAf {
        mainCount++;
        return {0.0f, 0.0f, 1.0f, 1.0f};
    });

    pipe.set_post_kernel([&](epi::RGBAf color, epi::Complexf z) -> epi::RGBAf {
        postCount++;
        return color;
    });

    // Execute with all stages enabled (0x0F)
    pipe.set_stage_mask(0x0F);
    pipe.execute(1.0f);

    assert(seed1Count > 0);
    assert(seed0Count > 0);
    assert(mainCount > 0);
    assert(postCount > 0);

    // Execute with only Main stage enabled (0x04)
    const int prevSeed0 = seed0Count;
    const int prevSeed1 = seed1Count;
    pipe.set_stage_mask(0x04);
    pipe.execute(2.0f);

    assert(seed0Count == prevSeed0);
    assert(seed1Count == prevSeed1);

    std::cout << "  [PASS] Pipeline execution and stage masking verified." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - PIPELINE ARCHITECTURE VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_rendertarget_sampling_and_wrapping();
    test_pipeline_stage_masking_and_execution();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL PIPELINE ARCHITECTURE CHECKS PASSED" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
