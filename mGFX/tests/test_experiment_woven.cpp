#include "ExperimentWovenProducer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << "failed " << __LINE__ << ": " #x "\n"; std::abort(); } } while (false)

namespace {
using namespace epi_sculpt;
using namespace experiment_woven_gpu_abi;

// Independent scalar double-precision interpretation of the supplied shader,
// evaluating a target pixel plus its horizontal and vertical quad neighbors.
double reference(const WovenDescriptorGpu& d, unsigned x, unsigned y, double time) {
    std::array<std::array<double, 2>, 3> p{};
    const std::array<unsigned, 3> xs{x, x ^ 1U, x};
    const std::array<unsigned, 3> ys{y, y, y ^ 1U};
    for (unsigned k = 0; k < 3; ++k) {
        p[k] = {(xs[k] + 0.5) / d.height * d.spatialScale,
                (ys[k] + 0.5) / d.height * d.spatialScale};
    }
    double cx = 0.0, cy = 0.0;
    for (unsigned i = 0; i < d.iterations; ++i) {
        for (auto& v : p) {
            const double mx = (6.0 * v[0] - 8.0 * v[1]) / 7.0;
            const double my = (8.0 * v[0] + 6.0 * v[1]) / 7.0;
            const bool crossed = d.warpMode == WovenWarpMode::Crossed;
            v = {mx + std::sin((crossed ? my : mx) + time) * d.warpAmplitude,
                 my + std::sin((crossed ? mx : my) + time) * d.warpAmplitude};
        }
        const double gain = d.height / 3000.0 * d.derivativeGain;
        cx += (std::abs(p[1][0] - p[0][0]) + std::abs(p[2][0] - p[0][0])) * gain;
        cy += (std::abs(p[1][1] - p[0][1]) + std::abs(p[2][1] - p[0][1])) * gain;
    }
    return std::clamp(cx * cx + cy * cy, 0.0, 1.0);
}

void checkPixels(const std::vector<ExperimentRgba8Pixel>& pixels,
    const WovenDescriptorGpu& d, float time) {
    CHECK(pixels.size() == *cellCount(d));
    for (unsigned y = 0; y < d.height; ++y) {
        for (unsigned x = 0; x < d.width; ++x) {
            const auto& c = pixels[y * d.width + x];
            const auto expected = std::lround(reference(d, x, y, time) * 255.0);
            // Finite-difference folds amplify float rounding. Two code values
            // allow that error but easily reject transpose, lane and phase bugs.
            if (std::abs(static_cast<long>(c[0]) - expected) > 2L) {
                std::cerr << "Woven " << d.width << 'x' << d.height << " pixel " << x << ',' << y
                    << " t=" << time << " GPU=" << static_cast<unsigned>(c[0])
                    << " reference=" << expected << '\n';
                CHECK(false);
            }
            CHECK(c[0] == c[1] && c[1] == c[2] && c[3] == 255U);
        }
    }
}

void checkAbiAndParameters() {
    WovenDescriptorGpu d{};
    CHECK(isValid(d));
    CHECK(*cellCount(d) == 960U * 540U);
    for (auto invalid : {0U, 4097U, std::numeric_limits<unsigned>::max()}) {
        d.width = invalid;
        CHECK(!isValid(d) && !cellCount(d));
    }
    d = {};
    d.iterations = 17U;
    CHECK(!isValid(d));
    d = {};
    d.warpAmplitude = std::numeric_limits<float>::quiet_NaN();
    CHECK(!isValid(d));
    d = {};
    d.warpMode = static_cast<WovenWarpMode>(2U);
    CHECK(!isValid(d));
    ExperimentWovenProducer producer;
    CHECK(!producer.produce(0U));
    CHECK(!producer.setRouteParameter("missing", 1.0f));
    CHECK(!producer.setRouteParameter("spatialScale", std::numeric_limits<float>::infinity()));
    CHECK(producer.setRouteParameter("iterations", 100.0f));
    CHECK(producer.fieldDescriptor().iterations == 16U);
    CHECK(producer.adjustRouteParameter(0U, -7));
    CHECK(producer.fieldDescriptor().iterations == 9U);
    CHECK(!producer.adjustRouteParameter(4U, 1));
}

struct Context {
    cl_context value = nullptr;
    ~Context() { if (value) clReleaseContext(value); }
};
} // namespace

int main(int argc, char** argv) {
    using namespace epi_sculpt;
    using namespace experiment_woven_gpu_abi;
    checkAbiAndParameters();
    const std::filesystem::path kernel = argc > 1 ? argv[1]
        : std::filesystem::path(MGFX_EPI_RESOURCE_ROOT) / "3dEpiSculpTMorph/kernels/ExperimentWoven.cl";
    cl_uint platformCount = 0;
    if (clGetPlatformIDs(0, nullptr, &platformCount) != CL_SUCCESS || platformCount == 0U) return 77;
    std::vector<cl_platform_id> platforms(platformCount);
    CHECK(clGetPlatformIDs(platformCount, platforms.data(), nullptr) == CL_SUCCESS);
    cl_device_id device = nullptr;
    for (auto platform : platforms) {
        if (clGetDeviceIDs(platform, CL_DEVICE_TYPE_ALL, 1, &device, nullptr) == CL_SUCCESS) break;
        device = nullptr;
    }
    if (!device) return 77;
    cl_int error = CL_SUCCESS;
    Context context{clCreateContext(nullptr, 1U, &device, nullptr, nullptr, &error)};
    CHECK(error == CL_SUCCESS && context.value);

    ExperimentWovenOpenClDispatcher dispatcher(context.value, device);
    dispatcher.initializeKernel(kernel.string());
    std::vector<ExperimentRgba8Pixel> pixels;
    // Includes helper lanes beyond odd image bounds and degenerate 1-pixel axes.
    for (auto mode : {WovenWarpMode::Crossed, WovenWarpMode::Aligned}) {
        for (auto extent : {std::array{1U, 1U}, std::array{1U, 5U}, std::array{7U, 1U},
                           std::array{63U, 35U}, std::array{128U, 72U}}) {
            WovenDescriptorGpu d{};
            d.warpMode = mode;
            d.width = extent[0]; d.height = extent[1];
            dispatcher.configure(d);
            for (const float time : {0.0f, 0.75f, 3.5f}) {
                dispatcher.setTime(time);
                CHECK(dispatcher.advance());
                dispatcher.readback(pixels);
                checkPixels(pixels, d, time);
            }
        }
        // With no warp the first linear map has row/column L1 norm 2; the
        // normalized derivative accumulation is c=(2*scale/3000,2*scale/3000).
        WovenDescriptorGpu linear{};
        linear.warpMode = mode;
        linear.width = 13U; linear.height = 7U;
        linear.iterations = 1U; linear.warpAmplitude = 0.0f;
        linear.spatialScale = 32.0f; linear.derivativeGain = 4.0f;
        dispatcher.configure(linear);
        dispatcher.setTime(0.0f);
        CHECK(dispatcher.advance());
        dispatcher.readback(pixels);
        const auto expected = std::lround(2.0 * std::pow(2.0 * 32.0 / 3000.0 * 4.0, 2) * 255.0);
        for (const auto& c : pixels) CHECK(c[0] == expected);
    }
    auto invalid = WovenDescriptorGpu{};
    invalid.height = 0U;
    bool rejected = false;
    try { dispatcher.configure(invalid); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected && dispatcher.advance());

    ExperimentWovenConfig config{};
    config.field.width = 128U; config.field.height = 72U;
    ExperimentWovenProducer producer(config);
    CHECK(producer.initializeOpenCl(context.value, device, kernel.string()));
    CHECK(producer.produce(0U));
    auto delivery = producer.acquireLatest();
    CHECK(delivery && delivery->manifest->isConsumable());
    CHECK(delivery->generation == 1U && delivery->manifest->simulationTime == 0.0f);
    CHECK(manifestSatisfiesRequirements(*delivery->manifest, *findAvailableExperimentCatalogEntry("woven")));
    const auto firstGeneration = delivery->generation;
    const auto* data = static_cast<const ExperimentRgba8Pixel*>(
        delivery->manifest->resources[0].hostStagedPayload);
    const std::vector<ExperimentRgba8Pixel> first(data, data + 128U * 72U);
    checkPixels(first, config.field, 0.0f);
    CHECK(producer.release(*delivery));
    CHECK(!producer.reloadKernel(kernel.string() + ".missing"));
    // A valid OpenCL source that lacks raster_woven tests kernel creation
    // failure after program build, not just the missing-file check.
    const auto wrongKernel = std::filesystem::path(MGFX_EPI_RESOURCE_ROOT)
        / "3dEpiSculpTMorph/kernels/ExperimentSwirl.cl";
    CHECK(!producer.reloadKernel(wrongKernel.string()));
    CHECK(producer.produce(60U));
    delivery = producer.acquireLatest();
    CHECK(delivery && delivery->generation == firstGeneration + 1U);
    CHECK(delivery->manifest->simulationTime == 1.0f && delivery->manifest->simulationStep == 60U);
    data = static_cast<const ExperimentRgba8Pixel*>(delivery->manifest->resources[0].hostStagedPayload);
    const std::vector<ExperimentRgba8Pixel> second(data, data + first.size());
    checkPixels(second, config.field, 1.0f);
    CHECK(first != second);
    producer.reset(2U, 0x1234U);
    CHECK(!producer.acquireLatest());
    CHECK(producer.produce(0U));
    delivery = producer.acquireLatest();
    CHECK(delivery && delivery->generation == firstGeneration + 2U);
    CHECK(delivery->manifest->resetEpoch == 2U && delivery->manifest->sourceStateIdentity == 0x1234U);
    producer.reset(1U, 0U); // Stale/invalid reset cannot rewind accepted lineage.
    CHECK(producer.acquireLatest()->generation == delivery->generation);
    CHECK(producer.reloadKernel(kernel.string()));

    // Both catalog IDs must select different immutable variants of the SAME
    // implementation. Supplying a crossed config cannot turn Woven 2 into 1.
    ExperimentWoven2Producer aligned(config);
    CHECK(aligned.catalogId() == "woven-2");
    CHECK(aligned.fieldDescriptor().warpMode == WovenWarpMode::Aligned);
    CHECK(aligned.initializeOpenCl(context.value, device, kernel.string()));
    CHECK(aligned.produce(0U));
    const auto alignedDelivery = aligned.acquireLatest();
    CHECK(alignedDelivery && alignedDelivery->manifest->isConsumable());
    CHECK(manifestSatisfiesRequirements(*alignedDelivery->manifest,
        *findAvailableExperimentCatalogEntry("woven-2")));
    data = static_cast<const ExperimentRgba8Pixel*>(alignedDelivery->manifest->resources[0].hostStagedPayload);
    const std::vector<ExperimentRgba8Pixel> alignedPixels(data, data + first.size());
    checkPixels(alignedPixels, aligned.fieldDescriptor(), 0.0f);
    CHECK(alignedPixels != first);
    ExperimentWoven2Producer defaultAligned;
    ExperimentWovenProducer defaultCrossed;
    CHECK(defaultAligned.fieldDescriptor().warpMode == WovenWarpMode::Aligned);
    CHECK(defaultCrossed.fieldDescriptor().warpMode == WovenWarpMode::Crossed);

    for (int output = 2; output < std::min(argc, 4); ++output) {
        WovenDescriptorGpu d{};
        d.warpMode = output == 2 ? WovenWarpMode::Crossed : WovenWarpMode::Aligned;
        dispatcher.configure(d);
        dispatcher.setTime(1.0f);
        CHECK(dispatcher.advance());
        dispatcher.readback(pixels);
        std::ofstream preview(argv[output], std::ios::binary);
        preview << "P6\n" << d.width << ' ' << d.height << "\n255\n";
        for (const auto& c : pixels) preview.write(reinterpret_cast<const char*>(c.data()), 3);
        CHECK(preview.good());
    }
    std::cout << "Woven 1/2 ABI, quad derivatives, CPU oracle, OpenCL, reload and publication checks passed\n";
}
