#include "ExperimentParticleFluidSurfaceField.h"
#include "ExperimentParticleFluidRoomAbi.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace epi_sculpt::particle_fluid_surface;
using Particle = std::array<float, 4>;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
std::size_t idx(unsigned x, unsigned y, unsigned z, unsigned n) {
    return x + std::size_t(n) * (y + std::size_t(n) * z);
}
FieldParameters parameters() {
    return {17U, {-1.0f, -1.0f, -1.0f}, {2.0f, 2.0f, 2.0f}, 0.45f, 0.25f};
}
void finiteBounds(const SurfaceField& field, const FieldParameters& p) {
    for (float value : field.values)
        check(std::isfinite(value) && value >= -p.supportRadius && value <= p.surfaceRadius,
              "field outside finite signed bounds");
}

void isolatedAndEmpty() {
    const auto p = parameters();
    const auto empty = buildSurfaceField({}, p);
    check(bool(empty), "empty input rejected");
    for (std::size_t i = 0; i < empty->values.size(); ++i)
        check(empty->moments[i].mass == 0 && empty->values[i] == -p.supportRadius,
              "empty grid not negative");
    for (float shift : {0.0f, 0.023f, -0.041f}) {
        const std::array<Particle, 1> particles{{{shift, 0.017f, -0.013f, 1.0f}}};
        const auto field = buildSurfaceField(particles, p);
        check(bool(field), "isolated particle rejected");
        finiteBounds(*field, p);
        unsigned checkedCrossing = 0;
        for (unsigned z = 0; z < p.axis; ++z)
            for (unsigned y = 0; y < p.axis; ++y)
                for (unsigned x = 0; x < p.axis; ++x) {
                    const auto i = idx(x, y, z, p.axis);
                    const double dx = (-1.0 + double(x) / 8.0) - particles[0][0];
                    const double dy = (-1.0 + double(y) / 8.0) - particles[0][1];
                    const double dz = (-1.0 + double(z) / 8.0) - particles[0][2];
                    const double d = std::sqrt(dx*dx + dy*dy + dz*dz);
                    if (std::abs(d - p.surfaceRadius) < 0.04) {
                        check(std::abs(field->values[i] - (p.surfaceRadius - d)) < 0.013,
                              "isolated surface differs from physical sphere near zero");
                        ++checkedCrossing;
                    }
                }
        check(checkedCrossing > 0, "isolated crossing untested");
    }
    SurfaceMoments tiny{1, 0, 0, 0};
    check(resolveField(tiny, p.supportRadius, p.surfaceRadius) < 0.0f,
          "tiny mass created ghost surface");
}

void spatialAndOrder() {
    const auto p = parameters();
    std::vector<Particle> particles{{-0.12f, 0, 0, 1}, {0.12f, 0, 0, 1},
        {-0.12f, 0, 0.12f, 1}, {0.12f, 0, 0.12f, 1}};
    const auto a = buildSurfaceField(particles, p);
    check(bool(a), "sheet rejected");
    check(a->values[idx(8, 8, 8, p.axis)] > 0.0f, "symmetric sheet disconnected at centre");
    std::reverse(particles.begin(), particles.end());
    const auto b = buildSurfaceField(particles, p);
    check(bool(b), "reordered sheet rejected");
    for (std::size_t i = 0; i < a->values.size(); ++i) {
        const auto& x = a->moments[i]; const auto& y = b->moments[i];
        check(x.mass == y.mass && x.x == y.x && x.y == y.y && x.z == y.z &&
              a->values[i] == b->values[i], "particle order changed field");
    }
    const std::array<Particle, 2> islands{{{-0.65f, 0, 0, 1}, {0.65f, 0, 0, 1}}};
    const auto separate = buildSurfaceField(islands, p);
    check(bool(separate) && separate->values[idx(8, 8, 8, p.axis)] == -p.supportRadius,
          "remote islands acquired a bridge");
    const auto& m = a->moments[idx(8, 8, 8, p.axis)];
    check(m.x == 0 && m.mass > 0, "symmetric centroid was not centred");
}

void boundaryAndCapacity() {
    FieldParameters p{9U, {-1.0f, -0.5f, -0.25f}, {2.0f, 1.0f, 0.5f}, 0.4f, 0.2f};
    const std::array<Particle, 1> corner{{{-1.0f, -0.5f, -0.25f, 1.0f}}};
    const auto edge = buildSurfaceField(corner, p);
    check(bool(edge) && edge->values.front() > 0.0f, "boundary particle was dropped");
    finiteBounds(*edge, p);
    std::vector<Particle> full(kMaxParticles, Particle{-0.9f, -0.5f, -0.25f, 1.0f});
    const auto maximum = buildSurfaceField(full, p);
    check(bool(maximum), "capacity rejected");
    const auto& centre = maximum->moments[idx(0, 0, 0, p.axis)];
    check(centre.mass > 0 && centre.x > 0, "signed moment not accumulated");
    for (const auto& m : maximum->moments) {
        check(m.mass >= 0 && m.mass <= (1 << 24), "mass overflow");
        for (auto v : {m.x, m.y, m.z})
            check(std::int64_t(v) >= -(std::int64_t(1) << 30) &&
                  std::int64_t(v) <= (std::int64_t(1) << 30), "moment overflow");
    }
    finiteBounds(*maximum, p);
    full.push_back(full.back());
    check(!buildSurfaceField(full, p), "excess particles accepted");
}

void invalidInput() {
    auto p = parameters();
    const std::array<Particle, 1> particle{{{0, 0, 0, 1}}};
    p.axis = 1; check(!buildSurfaceField(particle, p), "small axis accepted");
    p.axis = 129; check(!buildSurfaceField(particle, p), "large axis accepted");
    p = parameters(); p.boundsSize[0] = 0; check(!buildSurfaceField(particle, p), "zero extent accepted");
    p = parameters(); p.boundsMin[0] = std::numeric_limits<float>::infinity();
    check(!buildSurfaceField(particle, p), "nonfinite bounds accepted");
    p = parameters(); p.surfaceRadius = p.supportRadius;
    check(!buildSurfaceField(particle, p), "invalid radius accepted");
    p = parameters(); auto invalid = particle; invalid[0][3] = 0;
    check(!buildSurfaceField(invalid, p), "invalid homogeneous coordinate accepted");
    invalid = particle; invalid[0][0] = std::numeric_limits<float>::quiet_NaN();
    check(!buildSurfaceField(invalid, p), "nonfinite particle accepted");
}

void scientificParticleLimit() {
    epi_sculpt::experiment_particle_fluid_room_gpu_abi::ParticleFluidRoomDescriptorGpu descriptor{};
    descriptor.particleCount = kMaxParticles;
    check(epi_sculpt::experiment_particle_fluid_room_gpu_abi::isValid(descriptor),
          "scientific ABI rejected the accumulator's maximum particle count");
    ++descriptor.particleCount;
    check(!epi_sculpt::experiment_particle_fluid_room_gpu_abi::isValid(descriptor),
          "scientific ABI permits particles beyond accumulator proof");
}
} // namespace

int main() try {
    isolatedAndEmpty(); spatialAndOrder(); boundaryAndCapacity(); invalidInput(); scientificParticleLimit();
    std::cout << "particle fluid surface field checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n'; return 1;
}
