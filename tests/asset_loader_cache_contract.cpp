#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

#include "assets/ScenePreparation.h"
#include "mgfx/core/Log.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/TexturePayload.h"
#include "mgfx/scene/UniversalAssetLoader.h"

// Faults belong to this executable, never to the loader's public API. A unique
// Scene string identifies its candidate-copy allocation; the eviction log marks
// the index commit boundary. Only this thread's ordinary allocations are armed.
namespace cache_fault {
enum class Mode { None, Copy, IndexNode, IndexKey, Log };
constexpr std::size_t kFormatLength = 2048;
thread_local Mode mode = Mode::None;
thread_local bool afterImport = false;
thread_local bool fired = false;
thread_local int remaining = -1;

bool reject(std::size_t size) noexcept {
    const bool copy = mode == Mode::Copy && afterImport && size == kFormatLength + 1;
    if (copy || (remaining >= 0 && remaining-- == 0)) {
        fired = true;
        mode = Mode::None;
        remaining = -1;
        return true;
    }
    return false;
}

struct Scope {
    explicit Scope(Mode selected) noexcept {
        mode = selected;
        afterImport = fired = false;
        remaining = -1;
    }
    ~Scope() { mode = Mode::None; remaining = -1; afterImport = false; }
};
} // namespace cache_fault

void* operator new(std::size_t size) {
    if (cache_fault::reject(size)) throw std::bad_alloc();
    if (void* allocation = std::malloc(size == 0 ? 1 : size)) return allocation;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* allocation) noexcept { std::free(allocation); }
void operator delete[](void* allocation) noexcept { std::free(allocation); }
void operator delete(void* allocation, std::size_t) noexcept { std::free(allocation); }
void operator delete[](void* allocation, std::size_t) noexcept { std::free(allocation); }

namespace {
using namespace mgfx::scene;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct LoadCounts {
    std::mutex mutex;
    std::unordered_map<std::string, unsigned> byKind;

    unsigned increment(const std::string& kind) {
        std::scoped_lock lock(mutex);
        return ++byKind[kind];
    }
};

struct MissGate {
    std::atomic<unsigned> next{0};
    std::array<std::promise<void>, 2> arrived;
    std::array<std::promise<void>, 2> proceed;
    std::array<bool, 2> released{}; // Main-thread only.

    void enter() {
        const unsigned ticket = next.fetch_add(1);
        if (ticket >= 2) return;
        auto ready = proceed[ticket].get_future();
        arrived[ticket].set_value();
        ready.get();
    }
    void release(unsigned ticket) {
        if (!released[ticket]) {
            released[ticket] = true;
            proceed[ticket].set_value();
        }
    }
};

// Declare after futures: failure opens both gates before future destruction
// joins workers. A failed assertion must never strand a deliberately held miss.
struct ReleaseMisses {
    MissGate& gate;
    ~ReleaseMisses() { gate.release(0); gate.release(1); }
};

std::string storePixel(unsigned red) {
    const std::uint32_t edge = 1;
    std::array<std::uint8_t, 12> bytes{};
    std::memcpy(bytes.data(), &edge, sizeof(edge));
    std::memcpy(bytes.data() + 4, &edge, sizeof(edge));
    bytes[8] = static_cast<std::uint8_t>(red);
    bytes[11] = 255;
    return EmbeddedImageStore::instance().store("image/x-mgfx-raw-rgba", bytes.data(), bytes.size());
}

// Exercise the actual registry, geometry/validation and LRU with deterministic
// source ownership. Format parsing itself is outside this cache contract.
class FixtureLoader final : public IAssetFormatLoader {
public:
    explicit FixtureLoader(LoadCounts& counts, MissGate* gate = nullptr)
        : m_counts(counts), m_gate(gate) {}
    std::string_view formatName() const noexcept override { return "CACHE-FIXTURE"; }
    std::span<const std::string_view> extensions() const noexcept override {
        static constexpr std::array<std::string_view, 1> values{".cache"};
        return values;
    }
    bool canHandle(const AssetHeaderView& header) const noexcept override {
        return header.extensionIs(".cache");
    }
    AssetCapabilityReport staticCapabilities() const noexcept override { return {}; }
    bool load(std::string_view path, FormatLoadOutcome& out) override {
        const auto kind = std::filesystem::path(path).stem().string();
        const auto count = m_counts.increment(kind);
        if (m_gate) m_gate->enter();
        Scene scene;
        MaterialDef material;
        MeshData mesh;
        mesh.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}},
                         {{1, 0, 0}, {0, 0, 1}, {1, 0}},
                         {{0, 1, 0}, {0, 0, 1}, {0, 1}}};
        mesh.indices = {0, 1, 2};
        mesh.sourceHasNormals = mesh.sourceHasUv0 = true;
        scene.meshes.push_back(std::move(mesh));
        SceneObject object;
        object.mesh = object.material = 0;
        scene.objects.push_back(object);

        if (kind == "prepared" || kind == "mixed") {
            TextureSource prepared;
            // Retained provenance may point at a consumed embedded slot. The
            // immutable payload, rather than that URI, owns the cached bytes.
            prepared.uri = "embedded://18446744073709551615";
            prepared.preparedPayload = std::make_shared<const TexturePayload>(
                TexturePayload::fromPreparedMipData(TexturePayloadFormat::Rgba8Srgb,
                    TextureSource::Role::Color, 1, 1, {81, 0, 0, 255}, {{0, 1, 1, 0, 4}}));
            material.baseColor = 0;
            scene.textures.push_back(std::move(prepared));
        }
        if (kind == "embedded" || kind == "mixed") {
            TextureSource encoded;
            encoded.uri = storePixel(count);
            material.baseColor = static_cast<TextureIndex>(scene.textures.size());
            scene.textures.push_back(std::move(encoded));
        }
        if (kind == "external") {
            TextureSource external;
            external.uri = "reopenable-source.png";
            material.baseColor = 0;
            scene.textures.push_back(std::move(external));
        }
        scene.materials.push_back(material);
        if (kind == "publication") scene.sourceFormat.assign(cache_fault::kFormatLength, 'p');
        out.scene = std::move(scene);
        out.success = true;
        if (kind == "publication") cache_fault::afterImport = true;
        return true;
    }
private:
    LoadCounts& m_counts;
    MissGate* m_gate;
};

void registerFixture(UniversalAssetLoader& loader, LoadCounts& counts) {
    loader.registerFormatLoader(std::make_unique<FixtureLoader>(counts));
}

void checkConsumableReload(const std::filesystem::path& root) {
    auto& store = EmbeddedImageStore::instance();
    const auto baselineEntries = store.entryCount();
    const auto baselineBytes = store.totalBytes();
    LoadCounts counts;
    UniversalAssetLoader loader;
    registerFixture(loader, counts);
    const auto path = (root / "embedded.cache").string();
    auto first = loader.loadAsset(path);
    mdojo::EmbeddedSceneSourcesGuard firstSources(first.scene);
    auto second = loader.loadAssetAsync(path).get();
    mdojo::EmbeddedSceneSourcesGuard secondSources(second.scene);
    require(first.success && second.success, "embedded fixture failed validation");
    require(counts.byKind["embedded"] == 2 && loader.cacheSize() == 0,
            "consumable source scene entered the LRU");
    require(first.scene.textures[0].uri != second.scene.textures[0].uri,
            "independent load owners shared a consumable URI");
    const auto secondUri = second.scene.textures[0].uri;
    const auto sealedFirst = mdojo::prepareSceneForAdoption(std::move(first.scene));
    require(store.retrieve(secondUri, nullptr, nullptr), "first owner released second owner's source");
    const auto sealedSecond = mdojo::prepareSceneForAdoption(std::move(second.scene));
    require(sealedFirst->textures[0].preparedPayload->sourceDecodeSucceeded() &&
            sealedSecond->textures[0].preparedPayload->sourceDecodeSucceeded(),
            "independent reload decoded a missing-source fallback");
    require(sealedFirst->textures[0].preparedPayload->bytes()[0] == 1 &&
            sealedSecond->textures[0].preparedPayload->bytes()[0] == 2,
            "reload reused prior bytes instead of its own source");

    auto third = loader.loadAsset(path);
    mdojo::EmbeddedSceneSourcesGuard thirdSources(third.scene);
    const auto sealedThird = mdojo::prepareSceneForAdoption(std::move(third.scene));
    require(counts.byKind["embedded"] == 3 &&
            sealedThird->textures[0].preparedPayload->sourceDecodeSucceeded() &&
            sealedThird->textures[0].preparedPayload->bytes()[0] == 3,
            "reload after consumption returned a stale embedded URI");
    require(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
            "cache reload contract leaked encoded sources");
}

void checkReusableCacheAndMixedAdmission(const std::filesystem::path& root) {
    LoadCounts counts;
    UniversalAssetLoader loader({.cacheCapacity = 1});
    registerFixture(loader, counts);
    const auto preparedPath = (root / "prepared.cache").string();
    auto prepared = loader.loadAsset(preparedPath);
    auto copied = loader.loadAsset(preparedPath);
    require(prepared.success && copied.success && counts.byKind["prepared"] == 1 &&
            loader.cacheSize() == 1 && prepared.scene.textures[0].preparedPayload ==
            copied.scene.textures[0].preparedPayload, "immutable payload lost cache reuse/identity");
    copied.scene.materials[0].baseColorFactor.x = 0.25f;
    require(loader.loadAsset(preparedPath).scene.materials[0].baseColorFactor.x == 1,
            "caller mutated cached Scene value state");

    const auto baselineEntries = EmbeddedImageStore::instance().entryCount();
    for (int iteration = 0; iteration < 2; ++iteration) {
        auto mixed = loader.loadAsset((root / "mixed.cache").string());
        mdojo::EmbeddedSceneSourcesGuard mixedSources(mixed.scene);
        require(mixed.success && loader.cacheSize() == 1, "mixed scene changed useful cache capacity");
        const auto sealed = mdojo::prepareSceneForAdoption(std::move(mixed.scene));
        require(sealed->textures[1].preparedPayload->sourceDecodeSucceeded(),
                "mixed reload retained a stale unsealed source");
    }
    require(counts.byKind["mixed"] == 2 && loader.loadAsset(preparedPath).success &&
            counts.byKind["prepared"] == 1 &&
            EmbeddedImageStore::instance().entryCount() == baselineEntries,
            "mixed admission evicted reusable content or leaked sources");
    loader.invalidate(preparedPath);
    require(loader.cacheSize() == 0 &&
            validateTexturePayload(*prepared.scene.textures[0].preparedPayload).ok,
            "cache invalidation damaged a returned immutable payload");

    for (const auto kind : {"external", "plain"}) {
        const auto path = (root / (std::string(kind) + ".cache")).string();
        require(loader.loadAsset(path).success && loader.loadAsset(path).success &&
                counts.byKind[kind] == 1 && loader.cacheSize() == 1,
                "reopenable or textureless scene lost caching");
    }
    UniversalAssetLoader uncached({.cacheCapacity = 0});
    LoadCounts freshCounts;
    registerFixture(uncached, freshCounts);
    require(uncached.loadAsset(preparedPath).success && uncached.loadAsset(preparedPath).success &&
            freshCounts.byKind["prepared"] == 2 && uncached.cacheSize() == 0,
            "explicit cache disable was ignored");
}

void checkConcurrentPublication(const std::filesystem::path& root) {
    LoadCounts counts;
    MissGate gate;
    UniversalAssetLoader loader({.cacheCapacity = 2});
    loader.registerFormatLoader(std::make_unique<FixtureLoader>(counts, &gate));
    const auto path = (root / "prepared.cache").string();
    auto firstArrived = gate.arrived[0].get_future();
    auto secondArrived = gate.arrived[1].get_future();
    std::future<FormatLoadOutcome> first;
    std::future<FormatLoadOutcome> second;
    ReleaseMisses release{gate};
    first = std::async(std::launch::async, [&] { return loader.loadAsset(path); });
    require(firstArrived.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
            "first miss did not enter the format loader");
    second = std::async(std::launch::async, [&] { return loader.loadAsset(path); });
    require(secondArrived.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
            "second miss was coalesced or held under the cache lock");
    gate.release(0);
    auto winner = first.get(); // Entire first publication finishes before second.
    gate.release(1);
    auto independent = second.get();
    require(winner.success && independent.success && counts.byKind["prepared"] == 2 &&
            winner.scene.textures[0].preparedPayload != independent.scene.textures[0].preparedPayload &&
            loader.cacheSize() == 1, "concurrent misses lost independent results or duplicated LRU nodes");
    auto requireWinner = [&] {
        auto hit = loader.loadAsset(path);
        require(hit.success && hit.scene.textures[0].preparedPayload == winner.scene.textures[0].preparedPayload &&
                counts.byKind["prepared"] == 2, "late publication/eviction lost the first cache winner");
    };
    requireWinner();
    const auto plain = (root / "plain.cache").string();
    require(loader.loadAsset(plain).success && loader.cacheSize() == 2, "cache capacity changed");
    requireWinner(); // An old duplicate LRU node must not erase this index entry.
    require(loader.loadAsset((root / "external.cache").string()).success, "third key failed");
    requireWinner();
    require(loader.loadAsset(plain).success && counts.byKind["plain"] == 2 && loader.cacheSize() == 2,
            "LRU victim or index coherence changed after concurrent publication");
    loader.invalidate();
    require(loader.cacheSize() == 0 && validateTexturePayload(*winner.scene.textures[0].preparedPayload).ok &&
            validateTexturePayload(*independent.scene.textures[0].preparedPayload).ok,
            "cache retirement damaged independently returned payloads");
}

void checkPublicationRollback(const std::filesystem::path& root) {
    // This standalone executable owns its log sink; restore the default even
    // if an assertion throws. No cache mutex or logger implementation is mocked.
    struct ResetSink { ~ResetSink() { mgfx::log::setSink({}); } } reset;
    mgfx::log::setSink([](mgfx::log::Level, std::string_view tag, std::string_view message) {
        if (tag != "ASSET" || !message.starts_with("cache eviction candidate (LRU):")) return;
        if (cache_fault::mode == cache_fault::Mode::Log) {
            cache_fault::fired = true;
            throw std::runtime_error("eviction sink probe");
        }
        if (cache_fault::mode == cache_fault::Mode::IndexNode) cache_fault::remaining = 0;
        if (cache_fault::mode == cache_fault::Mode::IndexKey) cache_fault::remaining = 1;
    });
    auto& store = EmbeddedImageStore::instance();
    const auto entries = store.entryCount();
    const auto bytes = store.totalBytes();
    Scene unrelated;
    unrelated.textures.emplace_back().uri = storePixel(99);
    mdojo::EmbeddedSceneSourcesGuard unrelatedOwner(unrelated);
    for (const auto mode : {cache_fault::Mode::Copy, cache_fault::Mode::IndexNode,
                            cache_fault::Mode::IndexKey, cache_fault::Mode::Log}) {
        LoadCounts counts;
        UniversalAssetLoader loader({.cacheCapacity = 1});
        registerFixture(loader, counts);
        const auto prepared = (root / "prepared.cache").string();
        const auto candidate = (root / "publication.cache").string();
        auto accepted = loader.loadAsset(prepared);
        require(accepted.success, "prior cache generation was not admitted");
        bool propagated = false;
        {
            cache_fault::Scope fault(mode);
            try {
                auto unexpected = loader.loadAsset(candidate);
                mdojo::EmbeddedSceneSourcesGuard cleanup(unexpected.scene);
            } catch (const std::bad_alloc&) {
                propagated = mode != cache_fault::Mode::Log;
            } catch (const std::runtime_error& error) {
                propagated = mode == cache_fault::Mode::Log &&
                    std::string_view(error.what()) == "eviction sink probe";
            }
            require(propagated && cache_fault::fired, "publication fault did not escape its intended stage");
        }
        auto retained = loader.loadAsset(prepared);
        require(retained.success && loader.cacheSize() == 1 && counts.byKind["prepared"] == 1 &&
                retained.scene.textures[0].preparedPayload == accepted.scene.textures[0].preparedPayload,
                "failed publication evicted or corrupted the accepted cache entry");
        require(store.entryCount() == entries + 1 && store.totalBytes() == bytes + 12 &&
                store.retrieve(unrelated.textures[0].uri, nullptr, nullptr),
                "publication rollback leaked or released unrelated encoded inputs");
        auto retry = loader.loadAsset(candidate);
        require(retry.success && retry.scene.sourceFormat.size() == cache_fault::kFormatLength &&
                counts.byKind["publication"] == 2 && loader.cacheSize() == 1,
                "failed candidate became a cache hit or prevented retry");
        require(loader.loadAsset(candidate).success && counts.byKind["publication"] == 2,
                "successful retry was not cached");
    }
    unrelatedOwner.release();
    require(store.entryCount() == entries && store.totalBytes() == bytes,
            "publication rollback did not restore encoded-store baseline");
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::filesystem::path root = argc > 1 ? argv[1] :
            "build/audit/asset-loader-cache-contract";
        std::filesystem::create_directories(root);
        for (const auto kind : {"embedded", "prepared", "mixed", "external", "plain", "publication"}) {
            std::ofstream file(root / (std::string(kind) + ".cache"));
            file << "cache-fixture\n";
            require(file.good(), "could not write loader dispatch fixture");
        }
        checkConsumableReload(root);
        checkReusableCacheAndMixedAdmission(root);
        checkConcurrentPublication(root);
        checkPublicationRollback(root);
        std::puts("asset loader cache contract ok");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
