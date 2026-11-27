#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "render/OptionalContent.h"
#include "render/procedural/ProceduralRoomDecorator.h"

namespace mdojo {

[[nodiscard]] inline std::uint32_t checkedProceduralCrystalCount(
    std::uint32_t count, std::size_t instances) {
    if (instances > std::numeric_limits<std::uint32_t>::max() - count) {
        throw std::overflow_error("procedural transmissive crystal count exceeds capture capacity");
    }
    return count + static_cast<std::uint32_t>(instances);
}

// Semantic tags identify the generator's crystal objects, not material names
// or cluster statistics. Count only referenced drawable instances, matching
// SceneObject's empty-transforms -> one-instance adoption convention.
[[nodiscard]] inline std::uint32_t proceduralTransmissiveCrystalCount(
    const mgfx::scene::Scene& scene) {
    std::uint32_t count = 0;
    for (const auto& object : scene.objects) {
        const auto surface = object.metadata.find("mdojo:surface");
        if (surface == object.metadata.end()) continue;
        const std::string_view tag = surface->second;
        if (!tag.starts_with("crystal.") && tag != "zen.monolith") continue;
        if (object.material < 0 || static_cast<std::size_t>(object.material) >= scene.materials.size() ||
            object.mesh < 0 || static_cast<std::size_t>(object.mesh) >= scene.meshes.size()) continue;
        const auto& material = scene.materials[static_cast<std::size_t>(object.material)];
        const auto& mesh = scene.meshes[static_cast<std::size_t>(object.mesh)];
        if (!std::isfinite(material.transmission) || material.transmission <= 0.0f ||
            mesh.vertices.empty() || mesh.indices.empty()) continue;
        count = checkedProceduralCrystalCount(
            count, object.instanceTransforms.empty() ? 1u : object.instanceTransforms.size());
    }
    return count;
}

// Decoration discovery borrows the CPU room. Publication is returned only
// after the room is adopted and any optional decoration attempt is finished.
template <typename Handle>
struct ProceduralRoomPublication {
    Handle room;
    std::optional<Handle> decorations;
    std::uint32_t transmissiveCrystalCount = 0;
    std::vector<mgfx::pbr::LightDescriptor> lights;
    mgfx::pbr::Atmosphere atmosphere;
};

template <typename BuildDecorations, typename Adopt>
auto prepareProceduralRoomPublication(procedural::ProceduralDojoRoomBuildResult built,
                                      BuildDecorations&& buildDecorations, Adopt&& adopt) {
    using Handle = std::invoke_result_t<Adopt&, mgfx::scene::Scene>;
    auto decoration = buildOptionalContent(
        "procedural sanctuary decorations", "continuing with room shell only", [&] {
            return buildDecorations(built);
        });
    auto lights = built.scene.lights;
    auto atmosphere = built.scene.atmosphere;
    auto room = adopt(std::move(built.scene));
    std::optional<Handle> decorationHandle;
    std::uint32_t count = 0;
    if (decoration && !decoration->scene.objects.empty()) {
        auto decorationLights = std::move(decoration->scene.lights);
        std::uint32_t candidateCount = 0;
        decorationHandle = buildOptionalContent(
            "procedural sanctuary decorations", "continuing with room shell only", [&] {
                candidateCount = proceduralTransmissiveCrystalCount(decoration->scene);
                return adopt(std::move(decoration->scene));
            });
        if (decorationHandle) {
            count = candidateCount;
            constexpr std::size_t kMaxTotalSceneLights = 16u;
            for (auto& light : decorationLights) {
                if (lights.size() >= kMaxTotalSceneLights) break;
                lights.push_back(std::move(light));
            }
        }
    }
    return ProceduralRoomPublication<Handle>{std::move(room), std::move(decorationHandle),
                                             count, std::move(lights), atmosphere};
}

} // namespace mdojo
