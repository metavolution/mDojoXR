#include "ImplicitFrameProducer.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef MGFX_EPI_SCULPT_RAYMARCH_KERNEL_PATH
#error "MGFX_EPI_SCULPT_RAYMARCH_KERNEL_PATH must name SculptureRaymarch.cl"
#endif

using namespace epi_sculpt;

int runSmokeTest() {
    ImplicitFrameProducer::Config config{};
    config.kernelPath = MGFX_EPI_SCULPT_RAYMARCH_KERNEL_PATH;
    config.width = 32U;
    config.height = 18U;
    config.includeDepth = true;
    ImplicitFrameProducer producer(config);

    SculptureProgramParams params{};
    params.inner = InnerMap::Sinh;
    params.seedType = SeedType::Border;
    params.colorEffect = ColorEffectType::Bioluminescence;
    params.enable4D = 1U;
    params.latentW = 0.9f;
    producer.setCamera(
        0.45f, 0.15f, 2.75f,
        0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f);

    assert(producer.update(params, 0.0f, 0.0f, 1.0f / 60.0f, 1U));
    assert(producer.waitForGeneration(1U));
    assert(producer.hasValidOutput());
    assert(producer.getOutput().color.size() == 32U * 18U * 4U);
    assert(producer.getOutput().depth.size() == 32U * 18U);
    for (const float value : producer.getOutput().color) assert(std::isfinite(value));
    for (const float value : producer.getOutput().depth) assert(std::isfinite(value));
    const std::vector<float> euclideanFrame = producer.getOutput().color;
    const std::vector<float> euclideanDepth = producer.getOutput().depth;

    params.attractorStrength = 0.38f;
    assert(producer.update(params, 0.0f, 0.0f, 1.0f / 60.0f, 2U));
    assert(producer.waitForGeneration(2U));
    assert(producer.telemetry().deliveredGeneration == 2U);
    assert(producer.telemetry().pendingSlots == 0U);
    assert(producer.telemetry().droppedSubmissions == 0U);
    bool lensingChangedFrame = false;
    for (std::size_t i = 0; i < euclideanFrame.size(); ++i) {
        const float value = producer.getOutput().color[i];
        assert(std::isfinite(value));
        lensingChangedFrame = lensingChangedFrame
            || std::abs(value - euclideanFrame[i]) > 1.0e-5f;
    }
    if (!lensingChangedFrame) {
        float minDepth = euclideanDepth.front();
        float maxDepth = euclideanDepth.front();
        for (const float depth : euclideanDepth) {
            minDepth = std::min(minDepth, depth);
            maxDepth = std::max(maxDepth, depth);
        }
        std::cerr << "unchanged geodesic frame; Euclidean depth range "
                  << minDepth << ".." << maxDepth << '\n';
    }
    assert(lensingChangedFrame);

    std::cout << "[PASS] asynchronous implicit OpenCL geodesic delivery\n";
    return 0;
}

int main() {
    try {
        return runSmokeTest();
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        if (message.find("no OpenCL GPU device is available")
            != std::string::npos) {
            std::cout << "[SKIP] " << message << '\n';
            return 77;
        }
        throw;
    }
}
