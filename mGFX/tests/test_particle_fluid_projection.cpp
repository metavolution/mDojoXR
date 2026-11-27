// Native GPU regression for compression-only PBF pressure projection.
// No duplicated solver: restore actual state, dispatch the production OpenCL
// kernels, and compare against independent free-fall and two-particle formulas.
#include "ExperimentParticleFluidRoomOpenClDispatcher.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

#ifndef MGFX_PARTICLE_FLUID_KERNEL_PATH
#error "MGFX_PARTICLE_FLUID_KERNEL_PATH must name ExperimentParticleFluidRoom.cl"
#endif

namespace {
using namespace epi_sculpt;
using namespace experiment_particle_fluid_room_gpu_abi;
using Particle = ParticleFluidParticleGpu;
using Descriptor = ParticleFluidRoomDescriptorGpu;
using State = std::vector<Particle>;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Context {
    cl_context value = nullptr;
    ~Context() { if (value) clReleaseContext(value); }
};

// Thirty isolated background particles occupy distinct cells far from both
// fixtures and each other; all stay inside the default tank.
State isolatedBackground() {
    State p(32, Particle{0, 0, 0, 1});
    std::size_t i = 2;
    for (float y : {0.25f, 0.85f})
        for (float z : {-0.30f, 0.0f, 0.30f})
            for (float x : {-0.60f, -0.30f, 0.0f, 0.30f, 0.60f})
                p[i++] = {x, y, z, 1.0f};
    return p;
}

void validateState(const Descriptor& d, const State& p, const State& v) {
    require(p.size() == d.particleCount && v.size() == d.particleCount, "bad readback size");
    for (std::size_t i = 0; i < p.size(); ++i) {
        for (int k = 0; k < 4; ++k)
            require(std::isfinite(p[i][k]) && std::isfinite(v[i][k]), "nonfinite state");
        require(p[i][3] == 1.0f && v[i][3] == 0.0f, "invalid homogeneous state");
        require(std::abs(p[i][0]) <= d.containerHalfWidth - d.particleRadius + 1e-6f &&
                p[i][1] >= d.particleRadius - 1e-6f &&
                p[i][1] <= d.containerHeight - d.particleRadius + 1e-6f &&
                std::abs(p[i][2]) <= d.containerHalfDepth - d.particleRadius + 1e-6f,
                "particle outside tank");
    }
}

State advance(ExperimentParticleFluidRoomOpenClDispatcher& dispatcher,
              const Descriptor& d, const State& positions, State& velocity) {
    State initialVelocity(d.particleCount, Particle{0, 0, 0, 0});
    require(dispatcher.restoreNativeState(d, positions, initialVelocity, 0), "restore failed");
    require(dispatcher.advance(), "native step failed");
    State result;
    dispatcher.readbackNativeState(result, velocity);
    validateState(d, result, velocity);
    return result;
}

// Independent two-particle pressure correction, in metres. The normalized
// artificial-pressure coefficient is dimensionless; h² gives lambda units.
double pairOutwardDelta(double radius, double h) {
    constexpr double pi = 3.14159265358979323846;
    const double separation = 2.0 * radius;
    const auto poly6 = [h](double d) {
        return 315.0 / (64.0 * pi * std::pow(h, 9)) * std::pow(h*h - d*d, 3);
    };
    const double ratio = poly6(separation) / poly6(0.30 * h);
    const double scorr = -0.0015 * h*h * std::pow(ratio, 4);
    const double volume = std::pow(2.0 * radius, 3) * 0.82;
    const double gradientMagnitude = 45.0 / (pi * std::pow(h, 6))
        * std::pow(h - separation, 2);
    return -scorr * volume * gradientMagnitude;
}

void testFreeFall(ExperimentParticleFluidRoomOpenClDispatcher& dispatcher) {
    Descriptor d{};
    d.width = d.height = 16;
    d.particleCount = 32;
    State p = isolatedBackground();
    p[0] = {0, 0.06f, 0, 1};
    p[1] = {0.0f, 0.55f, 0.0f, 1};
    State v;
    const State actual = advance(dispatcher, d, p, v);
    require(std::abs(actual[0][1] - 0.057275f) < 2e-6f, "isolated free fall changed by pressure");
    require(std::abs(v[0][1] + 0.1635f) < 2e-4f, "isolated free-fall velocity wrong");
    require(std::abs(actual[0][0]) < 2e-6f && std::abs(actual[0][2]) < 2e-6f,
            "isolated free fall drifted laterally");
}

void testPair(ExperimentParticleFluidRoomOpenClDispatcher& dispatcher, float radius) {
    Descriptor d{};
    d.width = d.height = 16;
    d.particleCount = 32;
    d.solverIterations = 1;
    d.particleRadius = radius;
    d.smoothingRadius = 4.0f * radius;
    d.gravity = 0;
    d.viscosity = 0;
    State p = isolatedBackground();
    p[0] = {-radius, 0.5f, 0, 1};
    p[1] = { radius, 0.5f, 0, 1};
    State v;
    const State actual = advance(dispatcher, d, p, v);
    const double expected = pairOutwardDelta(radius, d.smoothingRadius);
    require(expected > 0.0, "invalid analytic pair expectation");
    require(std::abs((double(p[0][0]) - actual[0][0]) - expected) < 2e-7 &&
            std::abs((double(actual[1][0]) - p[1][0]) - expected) < 2e-7,
            "pair artificial-pressure displacement has wrong scale");
    require(std::abs(actual[0][1] - 0.5f) < 2e-6f &&
            std::abs(actual[1][1] - 0.5f) < 2e-6f, "pair moved off axis");
}

void testCompression(ExperimentParticleFluidRoomOpenClDispatcher& dispatcher) {
    Descriptor d{};
    d.width = d.height = 16;
    d.particleCount = 32;
    d.solverIterations = 1;
    d.gravity = 0;
    d.viscosity = 0;
    State p;
    for (int z = 0; z < 2; ++z)
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                p.push_back({(x - 1.5f) * .02f, .5f + (y - 1.5f) * .02f,
                             (z - .5f) * .02f, 1.0f});
    State v;
    const State actual = advance(dispatcher, d, p, v);
    const auto spread = [](const State& positions) {
        double sum = 0;
        for (const auto& p : positions)
            sum += double(p[0])*p[0] + double(p[1]-.5f)*(p[1]-.5f) + double(p[2])*p[2];
        return sum;
    };
    // Artificial pressure alone contributes about 0.0035 m² for this fixture;
    // the larger bound requires the compression constraint to participate.
    require(spread(actual) > spread(p) + 0.02, "compressed cluster pressure did not expand");
}
} // namespace

int main() try {
    cl_uint count = 0;
    const cl_int platformsStatus = clGetPlatformIDs(0, nullptr, &count);
    // CL_PLATFORM_NOT_FOUND_KHR may be absent from older OpenCL headers.
    if (platformsStatus == -1001 || (platformsStatus == CL_SUCCESS && count == 0)) return 77;
    require(platformsStatus == CL_SUCCESS, "OpenCL platform query failed");
    std::vector<cl_platform_id> platforms(count);
    require(clGetPlatformIDs(count, platforms.data(), nullptr) == CL_SUCCESS, "OpenCL platform enumeration failed");
    cl_device_id device = nullptr;
    for (auto platform : platforms) {
        const cl_int status = clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, 1, &device, nullptr);
        if (status == CL_SUCCESS) break;
        require(status == CL_DEVICE_NOT_FOUND, "OpenCL GPU query failed");
        device = nullptr;
    }
    if (!device) return 77;
    cl_int error = CL_SUCCESS;
    Context context{clCreateContext(nullptr, 1, &device, nullptr, nullptr, &error)};
    require(error == CL_SUCCESS && context.value, "OpenCL context creation failed");
    ExperimentParticleFluidRoomOpenClDispatcher dispatcher(context.value, device);
    dispatcher.initializeKernel(MGFX_PARTICLE_FLUID_KERNEL_PATH);
    testFreeFall(dispatcher);
    testPair(dispatcher, 0.03f);
    testPair(dispatcher, 0.015f);
    testCompression(dispatcher);
    std::puts("particle-fluid native projection regression passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "particle-fluid projection regression: %s\n", error.what());
    return 1;
}
