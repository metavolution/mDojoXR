#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/PresentationCaptureStamp.h"
#include "render/ProceduralRoomPublication.h"

namespace {
using namespace mdojo;
using namespace mdojo::procedural;

void require(bool condition, const char* message = "publication contract assertion failed") {
    // The production fallback catches exceptions from injected callbacks.
    // Test failures must not masquerade as a recoverable content failure.
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::abort();
    }
}

enum class Failure { None, Generation, Room, Decoration, AllocGeneration, AllocRoom,
                     AllocDecoration, VulkanGeneration, VulkanRoom, VulkanDecoration };

void fail(Failure actual, Failure recoverable, Failure allocation, Failure vulkan) {
    if (actual == recoverable) throw std::runtime_error("injected content failure");
    if (actual == allocation) throw std::bad_alloc();
    if (actual == vulkan) throw mgfx::vk::VulkanError("injected device failure", VK_ERROR_DEVICE_LOST);
}

void verify(Failure failure, bool empty = false, std::size_t roomLights = 2) {
    ProceduralDojoRoomBuildResult room;
    room.scene.objects.emplace_back();
    room.scene.lights.resize(roomLights);
    for (auto& light : room.scene.lights) light.radiance = 3.0f;
    room.scene.atmosphere.worldRadiance = 2.5f;
    std::vector<std::string> events;
    auto result = buildOptionalContent("room fixture", "deck fallback", [&] {
        return prepareProceduralRoomPublication(std::move(room),
            [&](const auto& source) {
                events.emplace_back("generate");
                require(source.scene.objects.size() == 1);
                fail(failure, Failure::Generation, Failure::AllocGeneration, Failure::VulkanGeneration);
                ProceduralRoomDecorationBuildResult decoration;
                if (!empty) decoration.scene.objects.emplace_back();
                decoration.scene.lights.resize(4);
                for (auto& light : decoration.scene.lights) light.radiance = 7.0f;
                decoration.stats.crystalClusterCount = 2;
                decoration.stats.geodeFractureCavityCount = 3;
                return decoration;
            },
            [&](mgfx::scene::Scene scene) {
                const bool isRoom = events.size() == 1;
                events.emplace_back(isRoom ? "room" : "decoration");
                require(scene.objects.size() == 1);
                if (isRoom) require(scene.lights.size() == roomLights);
                if (isRoom) fail(failure, Failure::Room, Failure::AllocRoom, Failure::VulkanRoom);
                else fail(failure, Failure::Decoration, Failure::AllocDecoration, Failure::VulkanDecoration);
                return isRoom ? 10 : 20;
            });
    });
    require(events.size() >= 2 && events[0] == "generate" && events[1] == "room");
    if (failure == Failure::Room) {
        require(!result && events.size() == 2);
        return;
    }
    require(result && result->room == 10 && result->atmosphere.worldRadiance == 2.5f);
    const bool adopted = failure == Failure::None && !empty;
    require(result->decorations.has_value() == adopted);
    if (adopted) require(*result->decorations == 20);
    require(result->transmissiveCrystalCount == 0,
            "cluster statistics without transmissive geometry must not claim optical instances");
    require(events.size() == ((failure == Failure::Generation || empty) ? 2u : 3u));
    const auto expected = roomLights + (adopted && roomLights < 16 ? std::min<std::size_t>(4, 16 - roomLights) : 0);
    require(result->lights.size() == expected);
    for (std::size_t i = 0; i < result->lights.size(); ++i)
        require(result->lights[i].radiance == (i < roomLights ? 3.0f : 7.0f));
}

void verifyOpticalPublication(bool transmissive, bool rejectAdoption = false) {
    ProceduralDojoRoomBuildResult room;
    unsigned adoptions = 0;
    auto publication = prepareProceduralRoomPublication(std::move(room),
        [&](const auto&) {
            ProceduralRoomDecorationBuildResult decoration;
            auto& scene = decoration.scene;
            scene.meshes.emplace_back();
            auto& mesh = scene.meshes.back();
            mesh.vertices.resize(3);
            mesh.vertices[0].position = {0, 0, 0};
            mesh.vertices[1].position = {1, 0, 0};
            mesh.vertices[2].position = {0, 1, 0};
            mesh.indices = {0, 1, 2};
            scene.meshes.emplace_back(); // Empty geometry must not count.
            scene.materials.resize(3);
            scene.materials[0].transmission = transmissive ? 0.7f : 0.0f;
            scene.materials[2].transmission = 1.0f; // Unreferenced material.
            auto object = [&](const char* surface, int material, int meshIndex,
                              std::size_t instances) {
                mgfx::scene::SceneObject value;
                value.mesh = meshIndex;
                value.material = material;
                value.metadata.emplace("mdojo:surface", surface);
                value.instanceTransforms.resize(instances, mgfx::math::mat4(1));
                scene.objects.push_back(std::move(value));
            };
            object("crystal.decorative", 0, 0, 0); // Empty transforms mean one instance.
            object("crystal.geode.druzy", 0, 0, 3);
            object("zen.monolith", 0, 0, 2);
            object("crystal.decorative", 1, 0, 5); // Opaque material.
            object("geode.cavity", 0, 0, 9); // Non-crystal objects do not count.
            object("botany.fern", 0, 0, 7);
            object("crystal.decorative", 0, 1, 4); // Empty mesh.
            object("crystal.decorative", -1, 0, 4);
            object("crystal.decorative", 10, 0, 4);
            object("crystal.decorative", 0, -1, 4);
            object("crystal.decorative", 0, 10, 4);
            decoration.stats.crystalClusterCount = 90;
            decoration.stats.geodeFractureCavityCount = 11;
            return decoration;
        },
        [&](mgfx::scene::Scene) {
            if (++adoptions == 2 && rejectAdoption)
                throw std::runtime_error("injected optical decoration rejection");
            return adoptions;
        });
    const std::uint32_t expected = transmissive && !rejectAdoption ? 6u : 0u;
    require(publication.transmissiveCrystalCount == expected,
            "optical count must reflect adopted referenced crystal instances, not cluster totals");
    require(publication.decorations.has_value() == !rejectAdoption);
    PresentationCaptureStamp stamp;
    stamp.qualityGeneration = 1;
    stamp.stylePublicationSha256 = std::string(64, 'a');
    stamp.transmissiveCrystalCount = publication.transmissiveCrystalCount;
    require(stamp.valid() == (expected == 0),
            "opaque decorations must admit capture without weakening the refraction gate");
    stamp.refractionEnabled = true;
    require(stamp.valid(), "a valid refraction-enabled optical stamp must remain admissible");
}
} // namespace

int main() {
    verifyOpticalPublication(false);
    verifyOpticalPublication(true);
    verifyOpticalPublication(true, true);
    const auto maxCount = std::numeric_limits<std::uint32_t>::max();
    require(checkedProceduralCrystalCount(maxCount - 1, 1) == maxCount);
    bool overflowRejected = false;
    try { (void)checkedProceduralCrystalCount(maxCount, 1); }
    catch (const std::overflow_error&) { overflowRejected = true; }
    require(overflowRejected, "optical instance count overflow must not wrap into capture evidence");
    verify(Failure::None);
    verify(Failure::None, true);
    verify(Failure::None, false, 15);
    verify(Failure::None, false, 16);
    verify(Failure::None, false, 17);
    verify(Failure::Generation);
    verify(Failure::Decoration);
    verify(Failure::Room);
    for (auto failure : {Failure::AllocGeneration, Failure::AllocRoom, Failure::AllocDecoration}) {
        bool propagated = false;
        try { verify(failure); } catch (const std::bad_alloc&) { propagated = true; }
        require(propagated);
    }
    for (auto failure : {Failure::VulkanGeneration, Failure::VulkanRoom, Failure::VulkanDecoration}) {
        bool propagated = false;
        try { verify(failure); } catch (const mgfx::vk::VulkanError& e) {
            propagated = e.result() == VK_ERROR_DEVICE_LOST;
        }
        require(propagated);
    }
    std::puts("procedural room publication contract ok");
}
