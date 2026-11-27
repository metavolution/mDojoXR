// Production snapshot and registration methods with real scene/store ownership.
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/ISceneContributor.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace mgfx {
namespace scene { struct SceneHandle { int token = 0; }; }
struct FrameLoop {
    bool active = false;
    bool frameActive() const noexcept { return active; }
};
struct Engine {
    std::vector<scene::ISceneContributor*> m_sceneContributors;
    FrameLoop* m_loop = nullptr;
    unsigned adoptCalls = 0;
    bool adoptedSourceAvailable = false;
    std::string adoptedSourcePath;
    void addSceneContributor(scene::ISceneContributor*);
    void removeSceneContributor(scene::ISceneContributor*);
    scene::Scene snapshotSceneContributors(const math::mat4&) const;
    scene::SceneHandle adoptSceneContributors(const math::mat4&);
    scene::SceneHandle adopt(const scene::Scene& snapshot) {
        ++adoptCalls;
        scene::EmbeddedSceneSourcesGuard cleanup(snapshot);
        adoptedSourcePath = snapshot.sourcePath;
        adoptedSourceAvailable = snapshot.textures.size() == 1 &&
            bool(scene::EmbeddedImageStore::instance().acquire(snapshot.textures[0].uri));
        return {42};
    }
};
#include "engine_contributors.inc"
namespace scene {
#include "embedded_release.inc"
}
}

namespace {
using namespace mgfx;
unsigned checks = 0;
void check(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}

struct Contributor final : scene::ISceneContributor {
    std::string name;
    bool active = true;
    unsigned calls = 0;
    std::function<void(scene::Scene&, const math::mat4&)> action;
    explicit Contributor(std::string value) : name(std::move(value)) {}
    std::string_view contributorName() const noexcept override { return name; }
    bool isContributorActive() const noexcept override { return active; }
    math::BoundingSphere boundingSphere() const noexcept override { return {}; }
    void getBoundingAABB(math::vec3& low, math::vec3& high) const noexcept override {
        low = math::vec3(0); high = math::vec3(0);
    }
    void contribute(scene::Scene& target, const math::mat4& root) override {
        ++calls;
        if (action) action(target, root);
    }
    std::span<const math::vec3> instanceVelocities() const noexcept override { return {}; }
};

std::string appendSource(scene::Scene& target, bool alias = false) {
    constexpr std::array<std::uint8_t, 4> bytes{1, 2, 3, 4};
    const auto uri = scene::EmbeddedImageStore::instance().store("image/test", bytes.data(), bytes.size());
    scene::TextureSource texture;
    texture.uri = uri;
    target.textures.push_back(texture);
    if (alias) target.textures.push_back(texture);
    return uri;
}

void rollback(std::size_t baselineEntries, std::size_t baselineBytes, const std::string& sentinel) {
    auto& store = scene::EmbeddedImageStore::instance();
    Engine engine;
    Contributor producer("producer"), failure("failure");
    std::string uri;
    producer.action = [&](scene::Scene& target, const math::mat4&) { uri = appendSource(target); };
    failure.action = [](scene::Scene&, const math::mat4&) { throw std::runtime_error("injected"); };
    engine.addSceneContributor(&producer); engine.addSceneContributor(&failure);
    bool caught = false;
    try { (void)engine.snapshotSceneContributors(math::mat4(1)); }
    catch (const std::runtime_error&) { caught = true; }
    check(caught && producer.calls == 1 && failure.calls == 1, "contributor failure not propagated");
    check(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes &&
          !store.acquire(uri), "rollback leaked appended source");
    check(bool(store.acquire(sentinel)), "rollback released unrelated source");
}

void successfulTransfer(std::size_t baselineEntries, std::size_t baselineBytes) {
    auto& store = scene::EmbeddedImageStore::instance();
    Engine engine;
    Contributor producer("producer");
    std::string uri;
    producer.action = [&](scene::Scene& target, const math::mat4&) { uri = appendSource(target, true); };
    engine.addSceneContributor(&producer);
    {
        auto result = engine.snapshotSceneContributors(math::mat4(1));
        check(result.textures.size() == 2 && result.textures[0].uri == uri &&
              result.textures[1].uri == uri, "snapshot alias transfer changed");
        check(bool(store.acquire(uri)) && store.entryCount() == baselineEntries + 1 &&
              store.totalBytes() == baselineBytes + 4, "snapshot released transferred source");
        scene::EmbeddedSceneSourcesGuard receiver(result);
    }
    check(!store.acquire(uri) && store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
          "receiver did not release aliased source");
}

void stableMembership() {
    Engine engine;
    Contributor a("a"), b("b"), c("c"), d("d");
    std::string order;
    bool edited = false;
    a.action = [&](scene::Scene&, const math::mat4&) {
        order += 'a';
        if (!edited) {
            edited = true;
            engine.removeSceneContributor(&b);
            engine.addSceneContributor(&d);
            c.active = false;
        }
    };
    b.action = [&](scene::Scene&, const math::mat4&) { order += 'b'; };
    c.action = [&](scene::Scene&, const math::mat4&) { order += 'c'; };
    d.action = [&](scene::Scene&, const math::mat4&) { order += 'd'; };
    for (auto* item : {&a, &b, &c}) engine.addSceneContributor(item);
    engine.addSceneContributor(&a); // Duplicate registration stays idempotent.
    (void)engine.snapshotSceneContributors(math::mat4(1));
    check(order == "ab", "entry-time contributor order changed");
    check(c.calls == 0 && d.calls == 0, "activity or deferred membership changed");
    order.clear();
    (void)engine.snapshotSceneContributors(math::mat4(1));
    check(order == "ad" && b.calls == 1 && d.calls == 1, "next snapshot membership changed");
}

void adoption(std::size_t baselineEntries, std::size_t baselineBytes) {
    auto& store = scene::EmbeddedImageStore::instance();
    FrameLoop loop;
    Engine engine;
    engine.m_loop = &loop;
    Contributor producer("producer");
    math::mat4 observed(1);
    std::string uri;
    producer.action = [&](scene::Scene& target, const math::mat4& root) {
        observed = root;
        target.sourcePath = "completed snapshot";
        uri = appendSource(target);
    };
    engine.addSceneContributor(&producer);
    math::mat4 root(1);
    root[3][0] = 7.0f;
    loop.active = true;
    bool caught = false;
    try { (void)engine.adoptSceneContributors(root); }
    catch (const std::logic_error&) { caught = true; }
    check(caught && producer.calls == 0 && engine.adoptCalls == 0 &&
          store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
          "active wrapper did work");
    loop.active = false;
    auto handle = engine.adoptSceneContributors(root);
    check(handle.token == 42 && producer.calls == 1 && engine.adoptCalls == 1 && observed == root,
          "healthy wrapper did not forward root and adoption");
    check(engine.adoptedSourcePath == "completed snapshot" && engine.adoptedSourceAvailable,
          "adoption sink did not receive live completed snapshot");
    check(!store.acquire(uri) && store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
          "adoption sink did not clean snapshot");
}
}

int main() try {
    auto& store = scene::EmbeddedImageStore::instance();
    constexpr std::array<std::uint8_t, 3> sentinelBytes{9, 8, 7};
    const auto sentinel = store.store("image/test", sentinelBytes.data(), sentinelBytes.size());
    const auto entries = store.entryCount(), bytes = store.totalBytes();
    rollback(entries, bytes, sentinel);
    successfulTransfer(entries, bytes);
    stableMembership();
    adoption(entries, bytes);
    check(bool(store.acquire(sentinel)), "unrelated sentinel was lost");
    store.release(sentinel);
    check(store.entryCount() == 0 && store.totalBytes() == 0, "fixture left registered sources");
    std::printf("Contributor snapshot transaction: %u checks passed\n", checks);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
}
