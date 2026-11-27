// CPU ownership checks for the real procedural generator and image store.
#include "mgfx/procedural/SpaceshipDojoRoom.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace mgfx;
using namespace mgfx::procedural;

namespace {
std::string_view activeFault;
int registrationCalls = 0;
void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
DojoRoomParams params(bool enabled = true) {
    DojoRoomParams p;
    p.tier = DojoPerformanceTier::Low;
    p.bayCount = 1;
    p.featureDensity = 0.2f;
    p.registerTexturesInEmbeddedStore = enabled;
    return p;
}
DojoRoomRecipe room(bool enabled = true) {
    DojoRoomRecipe r;
    r.baseRoom = params(enabled);
    r.extensions.stages.push_back({{RoomExtensionOp{}}});
    return r;
}
DojoTempleComplexRecipe complex(bool enabled = true) {
    DojoTempleComplexRecipe r;
    r.tier = DojoPerformanceTier::Low;
    r.featureDensity = 0.2f;
    TempleRoomNodeSpec node;
    node.recipe = room(enabled);
    r.nodes.push_back(std::move(node));
    return r;
}
void inspect(const scene::Scene& value, bool enabled, std::size_t entries) {
    auto& store = scene::EmbeddedImageStore::instance();
    scene::EmbeddedSceneSourcesGuard cleanup(value);
    require(!value.textures.empty(), "generated textures missing");
    std::size_t embedded = 0;
    for (const auto& texture : value.textures) {
        if (texture.uri.starts_with("embedded://")) {
            ++embedded;
            require(bool(store.acquire(texture.uri)), "returned URI unavailable");
        } else {
            require(!enabled && texture.uri.starts_with("procedural://"), "unexpected texture URI");
        }
    }
    require(enabled ? embedded == value.textures.size() : embedded == 0, "registration mode mismatch");
    require(store.entryCount() == entries + embedded, "registration count mismatch");
}
void baseline(std::size_t entries, std::size_t bytes, const std::string& sentinel, const char* label) {
    auto& store = scene::EmbeddedImageStore::instance();
    require(store.entryCount() == entries && store.totalBytes() == bytes, label);
    require(bool(store.acquire(sentinel)), "sentinel lost");
}
void successes(std::size_t entries, std::size_t bytes, const std::string& sentinel, bool enabled) {
    inspect(generateBaseDojoRoom(params(enabled)).scene, enabled, entries);
    baseline(entries, bytes, sentinel, "base cleanup");
    inspect(generateSpaceshipDojoRoom(room(enabled)).scene, enabled, entries);
    baseline(entries, bytes, sentinel, "extended cleanup");
    inspect(generateSpaceshipTempleComplex(complex(enabled)).mergedState.scene, enabled, entries);
    baseline(entries, bytes, sentinel, "complex cleanup");
    inspect(generateSpaceshipDojoScene(room(enabled)), enabled, entries);
    baseline(entries, bytes, sentinel, "room wrapper cleanup");
    inspect(generateSpaceshipTempleComplexScene(complex(enabled)), enabled, entries);
    baseline(entries, bytes, sentinel, "complex wrapper cleanup");
}
}

// Called only by the runner's temporary instrumented copy of the actual TU.
void dojoOwnershipFault(std::string_view point) {
    if (point == "registration" && ++registrationCalls != 2) return;
    if (point == activeFault) throw std::bad_alloc();
}

int main(int argc, char** argv) {
    try {
        auto& store = scene::EmbeddedImageStore::instance();
        const unsigned char payload[] = {9, 7, 3};
        const auto sentinel = store.store("sentinel", payload, sizeof payload);
        const auto entries = store.entryCount(), bytes = store.totalBytes();
        if (argc > 1) {
            activeFault = argv[1];
            bool caught = false;
            try {
                if (activeFault == "complex") (void)generateSpaceshipTempleComplex(complex());
                else if (activeFault == "extended") (void)generateSpaceshipDojoRoom(room());
                else (void)generateBaseDojoRoom(params());
            } catch (const std::bad_alloc&) { caught = true; }
            require(caught, "fault was not reached");
            const std::string label = std::string(activeFault) + " cleanup";
            baseline(entries, bytes, sentinel, label.c_str());
            activeFault = {};
            inspect(generateBaseDojoRoom(params()).scene, true, entries);
            baseline(entries, bytes, sentinel, "retry cleanup");
        } else {
            successes(entries, bytes, sentinel, true);
            successes(entries, bytes, sentinel, false);
        }
        store.release(sentinel);
        require(store.entryCount() == 0 && store.totalBytes() == 0, "final cleanup");
        std::cout << (argc > 1 ? argv[1] : "success") << ": passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
