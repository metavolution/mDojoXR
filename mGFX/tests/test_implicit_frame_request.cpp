#include "ImplicitFrameRequest.h"

#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

using namespace epi_sculpt;

int main() {
    SculptureProgramParams params{};
    params.inner = InnerMap::Sinh;
    params.reduction = ReductionMode::Grid;
    params.seedType = SeedType::WaveRing;
    params.seedAlpha = 0.625f;
    params.worldScale = 1.75f;
    params.radiusScale = 0.4f;
    params.latentW = -0.35f;
    params.attractorStrength = 0.38f;

    const ImplicitCamera camera{
        .position = {2.0f, 1.0f, 5.0f},
        .target = {0.0f, 0.25f, 0.0f},
        .up = {0.0f, 1.0f, 0.0f},
    };
    ImplicitFrameRequest request{};
    std::string diagnostic;
    assert(makeImplicitFrameRequest(
        params, 3.25f, 0.4f, 1.0f / 120.0f, 77U,
        1920U, 1080U, camera, request, diagnostic));
    assert(diagnostic.empty());

    const auto expectedParams = gpu_abi::packProgramParams(params);
    assert(std::memcmp(&request.params, &expectedParams, sizeof(expectedParams)) == 0);
    assert(request.frame.abiVersion == gpu_abi::kVersion);
    assert(request.frame.byteSize == gpu_abi::kFrameBytes);
    assert(request.frame.time == 3.25f);
    assert(request.frame.morph == 0.4f);
    assert(request.frame.deltaSeconds == 1.0f / 120.0f);
    assert(request.frame.generation == 77U);
    assert(request.width == 1920U && request.height == 1080U);
    assert(request.cameraPosition[0] == 2.0f);
    assert(request.cameraTarget[1] == 0.25f);
    assert(request.cameraUp[1] == 1.0f);
    assert(request.fovYRadians == camera.fovYRadians);
    assert(request.eyeSeparation == camera.eyeSeparation);
    assert(request.params.attractorStrength == 0.38f);

    SculptureProgramParams changed = params;
    changed.inner = InnerMap::Exp;
    changed.seedAlpha = 0.2f;
    ImplicitFrameRequest changedRequest{};
    assert(makeImplicitFrameRequest(
        changed, 9.0f, 0.8f, 0.02f, 78U,
        1920U, 1080U, camera, changedRequest, diagnostic));
    assert(changedRequest.params.innerId != request.params.innerId);
    assert(changedRequest.params.dynamicsSeed != request.params.dynamicsSeed);
    assert(changedRequest.frame.time != request.frame.time);
    assert(changedRequest.frame.morph != request.frame.morph);
    assert(changedRequest.frame.deltaSeconds != request.frame.deltaSeconds);
    assert(changedRequest.frame.generation == request.frame.generation + 1U);

    ImplicitFrameRequest rejected = request;
    assert(makeImplicitFrameRequest(
        params, 0.0f, 0.0f, 0.0f, 1U,
        1919U, 1080U, camera, rejected, diagnostic));

    ImplicitCamera stereoCamera = camera;
    stereoCamera.eyeSeparation = 0.065f;
    assert(!makeImplicitFrameRequest(
        params, 0.0f, 0.0f, 0.0f, 1U,
        1919U, 1080U, stereoCamera, rejected, diagnostic));
    assert(!diagnostic.empty());
    assert(rejected.frame.generation == 1U);

    ImplicitCamera invalidProjection = camera;
    invalidProjection.fovYRadians = 0.0f;
    assert(!makeImplicitFrameRequest(
        params, 0.0f, 0.0f, 0.0f, 2U,
        1920U, 1080U, invalidProjection, rejected, diagnostic));
    invalidProjection = camera;
    invalidProjection.eyeSeparation = -0.01f;
    assert(!makeImplicitFrameRequest(
        params, 0.0f, 0.0f, 0.0f, 2U,
        1920U, 1080U, invalidProjection, rejected, diagnostic));

    ImplicitCamera invalidCamera = camera;
    invalidCamera.position[0] = std::numeric_limits<float>::quiet_NaN();
    assert(!makeImplicitFrameRequest(
        params, 0.0f, 0.0f, 0.0f, 1U,
        1920U, 1080U, invalidCamera, rejected, diagnostic));

    invalidCamera = camera;
    invalidCamera.target = invalidCamera.position;
    assert(!makeImplicitFrameRequest(
        params, 0.0f, 0.0f, 0.0f, 1U,
        1920U, 1080U, invalidCamera, rejected, diagnostic));

    assert(!makeImplicitFrameRequest(
        params, 0.0f, 0.0f, -0.01f, 1U,
        1920U, 1080U, camera, rejected, diagnostic));

    SculptureProgramParams invalidMass = params;
    invalidMass.attractorStrength = std::numeric_limits<float>::quiet_NaN();
    assert(!makeImplicitFrameRequest(
        invalidMass, 0.0f, 0.0f, 0.0f, 3U,
        1920U, 1080U, camera, rejected, diagnostic));

    // Prepared requests use the same validator as convenience callers.
    auto invalidRequest = request;
    invalidRequest.params.abiVersion = 0;
    assert(!validateImplicitFrameRequest(invalidRequest, diagnostic));
    invalidRequest = request;
    invalidRequest.width = 0;
    assert(!validateImplicitFrameRequest(invalidRequest, diagnostic));
    invalidRequest = request;
    invalidRequest.params.opticalVolumetric[0] = std::numeric_limits<float>::infinity();
    assert(!validateImplicitFrameRequest(invalidRequest, diagnostic));
    invalidRequest = request;
    invalidRequest.cameraTarget = invalidRequest.cameraPosition;
    assert(!validateImplicitFrameRequest(invalidRequest, diagnostic));
    assert(validateImplicitFrameRequest(request, diagnostic));

    std::cout << "[PASS] truthful implicit frame request packing and validation\n";
    return 0;
}
