#include "render/procedural2B/Room05cSourcePayload.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using mgfx::procedural2B::AdmissionFailure;
using mgfx::procedural2B::GenerationAdmissionError;
using mdojo::procedural2B::admitRoom05cSourcePayload;
unsigned checks = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

template<class Fn> void rejects(Fn&& fn, AdmissionFailure expected, const char* message) {
    ++checks;
    try { fn(); }
    catch (const GenerationAdmissionError& error) {
        if (error.reason == expected) return;
        throw std::runtime_error(message);
    }
    throw std::runtime_error(message);
}
} // namespace

int main() try {
    mgfx::scene::Scene first, second;
    first.meshes.resize(1);
    first.meshes[0].chunks.resize(2);
    first.meshes[0].preparedTriangleSourceOrdinals.resize(3);
    second.meshes.resize(1);
    second.meshes[0].chunks.resize(1);
    second.meshes[0].preparedTriangleSourceOrdinals.resize(2);
    first.objects.resize(2);
    auto& rich = first.objects[0];
    rich.instanceAttributes.resize(2);
    rich.instanceTransforms.resize(2); // Retained but shadowed by attributes.
    rich.instanceTints.resize(2);
    rich.instancePbrOverrides.resize(2);
    auto& legacy = first.objects[1];
    legacy.instanceTransforms.resize(1);
    legacy.instanceTints.resize(1);
    legacy.instancePbrOverrides.resize(1);
    second.objects.resize(1); // One implicit instance, with no stream bytes.
    std::array<const mgfx::scene::Scene*, 2> scenes{&first, &second};
    constexpr std::size_t derivatives = 3u * sizeof(mgfx::scene::MeshChunk) + 5u * sizeof(std::uint32_t);
    constexpr std::size_t streams = 2u * sizeof(mgfx::scene::InstanceData) +
        3u * sizeof(mgfx::math::mat4) + 6u * sizeof(mgfx::math::vec4);
    const auto cost = admitRoom05cSourcePayload(scenes, 4, derivatives);
    require(cost.derivativeBytes == derivatives, "derivative element bytes incorrect");
    require(cost.instanceStreamBytes == streams, "rich and shadowed stream bytes incorrect");
    rejects([&] { (void)admitRoom05cSourcePayload(scenes, 4, derivatives - 1); },
            AdmissionFailure::GeometryBudget, "combined derivatives must reject above cap");
    rejects([&] { (void)admitRoom05cSourcePayload(scenes, 3, derivatives); },
            AdmissionFailure::InstanceBudget, "instance count must aggregate across domains");

    rich.instanceTransforms.resize(3);
    rejects([&] { (void)admitRoom05cSourcePayload(scenes, 4, derivatives); },
            AdmissionFailure::InstanceBudget, "oversized shadowed transforms accepted");
    rich.instanceTransforms.resize(2);
    rich.instanceTints.resize(3);
    rejects([&] { (void)admitRoom05cSourcePayload(scenes, 4, derivatives); },
            AdmissionFailure::InstanceBudget, "oversized shadowed tints accepted");
    rich.instanceTints.resize(2);
    rich.instancePbrOverrides.resize(3);
    rejects([&] { (void)admitRoom05cSourcePayload(scenes, 4, derivatives); },
            AdmissionFailure::InstanceBudget, "oversized shadowed overrides accepted");
    rich.instancePbrOverrides.resize(2);
    second.objects[0].instanceTints.resize(2);
    rejects([&] { (void)admitRoom05cSourcePayload(scenes, 4, derivatives); },
            AdmissionFailure::InstanceBudget, "oversized implicit-instance tints accepted");
    second.objects[0].instanceTints.clear();

    rejects([&] { (void)admitRoom05cSourcePayload(scenes, std::numeric_limits<std::size_t>::max(), derivatives); },
            AdmissionFailure::InvalidInput, "overflowing stream limit accepted");
    const std::array<const mgfx::scene::Scene*, 1> missing{nullptr};
    rejects([&] { (void)admitRoom05cSourcePayload(missing, 4, derivatives); },
            AdmissionFailure::InvalidInput, "null source scene accepted");
    const auto again = admitRoom05cSourcePayload(scenes, 4, derivatives);
    require(again.derivativeBytes == cost.derivativeBytes && again.instanceStreamBytes == cost.instanceStreamBytes,
            "failed admission spent state or mutated input");
    std::cout << "Room05c source payload: " << checks << " checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Room05c source payload: " << error.what() << '\n';
    return 1;
}
