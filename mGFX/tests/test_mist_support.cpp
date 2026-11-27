// Exercise the actual CPU deposition and conservative producer metadata.  The
// interpolation footprint check is independent of the producer's bound math.
#include "ExperimentMistDeposition.h"
#include "ExperimentMistSamplingSupport.h"
#include "ExperimentMistVolumeGpuAbi.h"
#include "ExperimentResourceManifest.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <vector>

using namespace epi_sculpt;
using Field = experiment_mist_field_gpu_abi::MistFieldDescriptorGpu;
using Particle = experiment_particle_gpu_abi::ParticleGpu;
using Voxel = experiment_mist_field_gpu_abi::MistVoxelGpu;
using Support = ExperimentVolumeSamplingSupport;
namespace particle = experiment_particle_gpu_abi;
namespace volume = experiment_mist_volume_gpu_abi;

void require(bool condition, const char* what) {
    if (!condition) { std::cerr << "mist support: " << what << '\n'; std::exit(1); }
}

Field field(std::array<std::uint32_t, 3> n,
            std::array<float, 3> lo = {-5.f, 2.f, -1.f},
            std::array<float, 3> hi = {7.f, 3.f, 23.f}) {
    Field f{};
    f.identity[2] = n[0]; f.identity[3] = n[1];
    f.extentCadence[0] = n[2]; f.extentCadence[1] = 10000;
    for (int a = 0; a < 3; ++a) { f.worldMinimum[a] = lo[a]; f.worldMaximum[a] = hi[a]; }
    return f;
}
Particle makeParticle(const Field& f, std::array<float, 3> uvw) {
    Particle p{};
    for (int a = 0; a < 3; ++a)
        p.positionRadius[a] = f.worldMinimum[a] + uvw[a] * (f.worldMaximum[a] - f.worldMinimum[a]);
    p.positionRadius[3] = 0.0001f;
    p.velocityAge = {1.f, -2.f, 0.5f, 0.f};
    p.lifetimeDragDensity = {2.f, 0.5f, 1000.f, 0.f};
    p.identity[2] = particle::ParticleClassActive | particle::ParticleClassFineMist;
    return p;
}

// A positive occupied voxel i contributes to sampler coordinates in the open
// interval ((i-1)/(N-1), (i+1)/(N-1)), clipped to [0,1]. N=1 covers
// the entire axis. Containing each Cartesian footprint proves every positive
// trilinear contribution survives a strict support test, including boundaries.
void checkFootprints(const Field& f, const std::vector<Voxel>& voxels, const Support& support) {
    const std::uint32_t n[3] = {f.identity[2], f.identity[3], f.extentCadence[0]};
    bool any = false;
    for (std::uint32_t z = 0; z < n[2]; ++z)
        for (std::uint32_t y = 0; y < n[1]; ++y)
            for (std::uint32_t x = 0; x < n[0]; ++x) {
                const auto& v = voxels[x + n[0] * (y + n[1] * z)];
                if (!(v.waterMoments[0] > 0.f || v.waterMoments[1] > 0.f)) continue;
                any = true;
                require(support.kind != Support::Kind::Empty, "empty support contained deposited water");
                if (support.kind != Support::Kind::Bounded) continue;
                const std::uint32_t index[3] = {x, y, z};
                for (int a = 0; a < 3; ++a) {
                    const double low = n[a] == 1 ? 0. : std::max(0., (double(index[a]) - 1.) / (n[a] - 1));
                    const double high = n[a] == 1 ? 1. : std::min(1., (double(index[a]) + 1.) / (n[a] - 1));
                    // Shader expands support by 1e-5 and clamps sampling to the field.
                    require(double(support.minimum[a]) - 1e-5 <= low &&
                            double(support.maximum[a]) + 1e-5 >= high,
                            "occupied voxel has a positive interpolation footprint outside support");
                }
            }
    if (support.kind == Support::Kind::Empty) require(!any, "empty support has positive voxels");
}
Support exercise(const Field& f, const std::vector<Particle>& particles) {
    std::vector<Voxel> voxels;
    require(resetMistField(f, voxels), "field reset failed");
    (void)depositFineMist(particles, f, voxels);
    auto support = deriveSprinklerMistSamplingSupport(f, particles);
    auto checked = validatedMistSamplingSupport(support, f);
    require(checked.kind == support.kind, "derived support did not validate");
    checkFootprints(f, voxels, checked);
    return checked;
}

void checkPublicationGuard();

int main() {
    auto f = field({17, 11, 9});
    auto center = makeParticle(f, {0.5f, 0.5f, 0.5f});
    auto bounded = exercise(f, {center});
    require(bounded.kind == Support::Kind::Bounded, "ordinary particle was not bounded");
    require(bounded.minimum[0] > 0.f && bounded.maximum[0] < 1.f,
            "ordinary support did not narrow the field");
    auto empty = exercise(f, {});
    require(empty.kind == Support::Kind::Empty, "empty generation was not empty");
    auto inactive = center; inactive.identity[2] &= ~particle::ParticleClassActive;
    auto coarse = center; coarse.identity[2] &= ~particle::ParticleClassFineMist;
    auto outside = makeParticle(f, {1.f, 0.5f, 0.5f});
    require(exercise(f, {inactive, coarse, outside}).kind == Support::Kind::Empty,
            "rejected particles were not empty");
    auto bad = center; bad.positionRadius[0] = std::numeric_limits<float>::quiet_NaN();
    require(exercise(f, {bad}).kind == Support::Kind::Unknown, "nonfinite candidate did not fall back");
    exercise(f, {makeParticle(f, {0.f, 0.f, 0.f}),
                 makeParticle(f, {std::nextafter(1.f, 0.f), 0.3f, 0.7f}), inactive, coarse, outside});
    exercise(field({1, 1, 1}), {makeParticle(field({1, 1, 1}), {0.5f, 0.5f, 0.5f})});
    auto singleAxis = field({1, 13, 7});
    exercise(singleAxis, {makeParticle(singleAxis, {0.9f, 0.2f, 0.6f})});
    std::mt19937 rng(28741);
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    for (int trial = 0; trial < 80; ++trial) {
        std::vector<Particle> input;
        for (int i = 0; i < 12; ++i) {
            auto p = makeParticle(f, {unit(rng), unit(rng), unit(rng)});
            if (i % 5 == 0) p.identity[2] &= ~particle::ParticleClassActive;
            if (i % 7 == 0) p.identity[2] &= ~particle::ParticleClassFineMist;
            if (i % 11 == 0) p.positionRadius[3] = 0.01f; // rejected by deposition
            input.push_back(p);
        }
        exercise(f, input);
    }
    // Legal descriptors outside the certified numerical domain must remain
    // unknown even when there are no active particles.
    auto extreme = field({2, 3, 4}, {-20000.f, 2.f, -1.f}, {20000.f, 3.f, 23.f});
    require(exercise(extreme, {}).kind == Support::Kind::Unknown,
            "extreme empty domain was incorrectly certified");
    require(exercise(extreme, {makeParticle(extreme, {0.5f, 0.5f, 0.5f})}).kind == Support::Kind::Unknown,
            "extreme populated domain was incorrectly certified");
    auto tiny = field({2, 3, 4}, {0.f, 2.f, -1.f}, {0.001f, 3.f, 23.f});
    require(exercise(tiny, {}).kind == Support::Kind::Unknown,
            "tiny domain was incorrectly certified");

    auto mismatched = bounded; ++mismatched.extent[0];
    require(validatedMistSamplingSupport(mismatched, f).kind == Support::Kind::Unknown,
            "mismatched extent retained culling");
    mismatched = bounded; mismatched.worldMaximum[1] += 1.f;
    require(validatedMistSamplingSupport(mismatched, f).kind == Support::Kind::Unknown,
            "mismatched world bounds retained culling");
    mismatched = bounded; mismatched.minimum[0] = std::numeric_limits<float>::quiet_NaN();
    require(validatedMistSamplingSupport(mismatched, f).kind == Support::Kind::Unknown,
            "nonfinite support retained culling");
    auto malformed = bounded; ++malformed.version;
    require(validatedMistSamplingSupport(malformed, f).kind == Support::Kind::Unknown,
            "unsupported version retained culling");
    malformed = bounded; malformed.minimum[0] = 0.9f; malformed.maximum[0] = 0.1f;
    require(validatedMistSamplingSupport(malformed, f).kind == Support::Kind::Unknown,
            "inverted bounds retained culling");
    auto wrongEmpty = empty; ++wrongEmpty.extent[1];
    require(validatedMistSamplingSupport(wrongEmpty, f).kind == Support::Kind::Unknown,
            "mismatched empty support retained culling");
    require(validatedMistSamplingSupport(std::nullopt, f).kind == Support::Kind::Unknown,
            "missing support retained culling");

    static_assert(sizeof(volume::MistVolumeOpticsGpu) == 192);
    static_assert(offsetof(volume::MistVolumeOpticsGpu, samplingMinimum) == 160);
    static_assert(offsetof(volume::MistVolumeOpticsGpu, samplingMaximum) == 176);
    ExperimentMistOpticsConfig optics{};
    optics.windAdvectionTimeSeconds = 0.27f;
    const auto packed = volume::makeMistVolumeOpticsGpu(f, optics, 12.f, bounded);
    require(packed.identity[0] == 2 && packed.identity[1] == 192 && volume::isValid(packed), "ABI v2 header invalid");
    require(packed.samplingMinimum[3] == 2.f, "bounded support not packed");
    for (int a = 0; a < 3; ++a) {
        require(packed.samplingMinimum[a] == bounded.minimum[a] &&
                packed.samplingMaximum[a] == bounded.maximum[a], "packed bounds changed");
    }
    require(packed.mistDynamics[1] == optics.windAdvectionTimeSeconds, "advection metadata lost");
    require(volume::makeMistVolumeOpticsGpu(f, optics, 12.f, empty).samplingMinimum[3] == 1.f,
            "empty support not packed");
    require(volume::makeMistVolumeOpticsGpu(f, optics, 12.f, mismatched).samplingMinimum[3] == 0.f,
            "invalid support did not fall back");
    require(volume::makeMistVolumeOpticsGpu(f, optics, 12.f).samplingMinimum[3] == 0.f,
            "missing support did not fall back");
    checkPublicationGuard();
    std::cout << "Conservative mist support covers actual deposition, ABI and publication fallbacks\n";
}

// Execute the actual bridge guards with small stand-ins for Vulkan ownership.
// Production key and method definitions are extracted verbatim by the runner.
using VkDescriptorSet = int;
constexpr int VK_NULL_HANDLE = 0;
struct FakeSampledImage { bool valid() const { return true; } };
namespace mgfx {
struct ProceduralPayload {
    int descriptorSet = 0;
    FakeSampledImage sampledImage{};
    std::shared_ptr<void> resourceOwner;
    std::size_t retainedResourceBytes = 0;
    template<class T> void setPushConstants(const T&) {}
};
struct Engine {
    bool exposed = false;
    void setProceduralPayload(const ProceduralPayload& payload) { exposed = payload.descriptorSet != 0; }
};
}
namespace epi_sculpt {
#include "mist_publication_key.inc"
struct FakeResources {
    ExperimentVolumePublicationKey accepted{}, pending{};
    bool initialized = true;
    int uniformWrites = 0;
    std::size_t retainedBytes = 0;
    bool ready() const { return initialized || pending.generation != 0; }
    bool retain(mgfx::Engine&, const std::shared_ptr<FakeResources>&) { return true; }
    bool prepareUniform(mgfx::Engine&, const void*, std::size_t) { ++uniformWrites; return true; }
    VkDescriptorSet preparedDescriptor(mgfx::Engine&) { return 1; }
    FakeSampledImage sampledImageView() { return {}; }
    bool declareSampledImage(mgfx::Engine&, const std::shared_ptr<FakeResources>&) { return true; }
};
struct MistProceduralPushConstants { int audioSpectrum = 0; float temporalFeedbackBlend = 0; int temporalReset = 0; };
bool validMistUniform(const volume::MistVolumeOpticsGpu& v) { return volume::isValid(v); }
struct ExperimentMistVolumeRenderBridge {
    std::shared_ptr<FakeResources> resources_;
    std::optional<ExperimentResourceDescriptor> desiredPublication_;
    std::optional<Field> acceptedField_;
    Support acceptedSupport_{};
    volume::MistVolumeOpticsGpu desiredUniform_{};
    int audioSpectrum_ = 0;
    float temporalFeedbackBlend_ = 0;
    bool setOptics(const ExperimentMistOpticsConfig&) noexcept;
    bool matchesImagePublication() const noexcept;
    bool bind(mgfx::Engine&) const;
    void clear(mgfx::Engine&) const;
    bool valid() const noexcept;
};
#include "mist_publication_production.inc"
}

void checkPublicationGuard() {
    ExperimentMistVolumeRenderBridge bridge;
    mgfx::Engine engine;
    require(!bridge.valid() && !bridge.bind(engine), "missing resources passed bridge guard");
    bridge.resources_ = std::make_shared<FakeResources>();
    require(!bridge.valid() && !bridge.bind(engine), "missing publication passed bridge guard");
    ExperimentResourceDescriptor descriptor{};
    descriptor.generation = 11; descriptor.resetEpoch = 3; descriptor.sourceStateIdentity = 4;
    descriptor.id.value = 7; descriptor.schemaVersion = 1;
    bridge.desiredPublication_ = descriptor;
    bridge.acceptedField_ = field({17, 11, 9});
    ExperimentMistOpticsConfig optics{};
    bridge.desiredUniform_ = volume::makeMistVolumeOpticsGpu(*bridge.acceptedField_, optics, 12.f);
    auto old = volumePublicationKey(descriptor);
    auto next = old; ++next.generation;
    bridge.resources_->accepted = old;
    require(bridge.valid() && bridge.bind(engine) && engine.exposed && bridge.setOptics(optics),
            "matching accepted publication was rejected");
    descriptor.generation = next.generation;
    bridge.desiredPublication_ = descriptor;
    bridge.resources_->pending = next;
    require(bridge.valid() && bridge.bind(engine) && bridge.setOptics(optics),
            "matching pending publication was rejected");
    // A rejected submission clears pending while the old image stays accepted.
    bridge.resources_->pending = {};
    int previousWrites = bridge.resources_->uniformWrites;
    auto previousUniform = bridge.desiredUniform_;
    optics.windAdvectionTimeSeconds = 0.42f;
    require(!bridge.valid() && !bridge.bind(engine) && !engine.exposed && !bridge.setOptics(optics),
            "failed copy exposed the old image with new presentation");
    require(bridge.resources_->uniformWrites == previousWrites &&
            bridge.desiredUniform_.mistDynamics == previousUniform.mistDynamics,
            "failed copy still updated presentation");
    // A successful commit promotes exactly the pending identity to accepted.
    bridge.resources_->accepted = next;
    require(bridge.valid() && bridge.bind(engine) && bridge.setOptics(optics),
            "committed publication was rejected");
    for (int mismatch = 0; mismatch < 4; ++mismatch) {
        auto bad = next;
        if (mismatch == 0) ++bad.resetEpoch;
        if (mismatch == 1) ++bad.sourceStateIdentity;
        if (mismatch == 2) ++bad.resourceId;
        if (mismatch == 3) ++bad.schemaVersion;
        bridge.resources_->pending = bad;
        require(!bridge.valid() && !bridge.bind(engine) && !bridge.setOptics(optics),
                "different pending identity matched accepted publication");
    }
}
