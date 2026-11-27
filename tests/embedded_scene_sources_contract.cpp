// Actual scene cleanup, decoder and TaskGraph; no Vulkan or loader linkage.
// This target alone defines STB_IMAGE_IMPLEMENTATION for TextureDecode.cpp.
#include <array>
#include <atomic>
#include <cstring>
#include <cstdio>
#include <future>
#include <stdexcept>
#include <type_traits>

#include "assets/ScenePreparation.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/scene/EmbeddedImageStore.h"

namespace {
using namespace mgfx::scene;

static_assert(std::is_same_v<mdojo::EmbeddedSceneSourcesGuard, EmbeddedSceneSourcesGuard>);
static_assert(!std::is_copy_constructible_v<EmbeddedSceneSourcesGuard>);
static_assert(!std::is_move_constructible_v<EmbeddedSceneSourcesGuard>);
static_assert(!std::is_constructible_v<EmbeddedSceneSourcesGuard, Scene&&>);
static_assert(!std::is_constructible_v<EmbeddedSceneSourcesGuard, const Scene&&>);

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

constexpr std::array<std::uint8_t, 8> pixels{1, 23, 45, 255, 67, 89, 101, 127};

std::string image() {
    std::array<std::uint8_t, 16> bytes{};
    const std::uint32_t width = 2, height = 1;
    std::memcpy(bytes.data(), &width, 4);
    std::memcpy(bytes.data() + 4, &height, 4);
    std::memcpy(bytes.data() + 8, pixels.data(), pixels.size());
    return EmbeddedImageStore::instance().store(
        "image/x-mgfx-raw-rgba", bytes.data(), bytes.size());
}

void checkPixels(const DecodedImage& decoded) {
    require(decoded.ok && decoded.width == 2 && decoded.height == 1,
            "shared source became a decoder fallback");
    require(std::memcmp(decoded.pixels.get(), pixels.data(), pixels.size()) == 0,
            "decoded owning bytes changed");
}

// Test-host drain stands in only for adoption's existing waitAll boundary;
// native upload retirement is deliberately outside this CPU contract.
struct WorkerDrain {
    mgfx::core::TaskGraph& tasks;
    ~WorkerDrain() { tasks.waitAll(); }
};

// Opening on unwind prevents an assertion from stranding a waiting worker.
struct Gate {
    std::promise<void> promise;
    std::shared_future<void> ready = promise.get_future().share();
    bool opened = false;
    void open() {
        if (opened) return;
        promise.set_value();
        opened = true;
    }
    ~Gate() { open(); }
};

void checkConcurrentReaders(unsigned earlyRole, bool earlyPrepared) {
    auto& store = EmbeddedImageStore::instance();
    const auto baselineEntries = store.entryCount(), baselineBytes = store.totalBytes();
    Scene source;
    source.textures.emplace_back().uri = image();
    source.textures.push_back(source.textures.front());
    source.textures[1].role = TextureSource::Role::Normal;
    source.textures[1].sRGB = false;
    EmbeddedSceneSourcesGuard sources(source);
    mgfx::core::TaskGraph tasks(2);
    std::promise<void> borrowing;
    WorkerDrain drain{tasks};
    Gate gate;
    const auto lateRole = 1u - earlyRole;
    auto late = tasks.enqueue([&, wait = gate.ready, uri = source.textures[lateRole].uri] {
        const std::uint8_t* borrowed = nullptr;
        std::size_t size = 0;
        const bool found = store.retrieve(uri, &borrowed, &size);
        borrowing.set_value();
        wait.wait();
        require(found && size == 16, "reader could not borrow encoded source");
        require(std::memcmp(borrowed + 8, pixels.data(), pixels.size()) == 0,
                "peer completion invalidated a live borrowed pointer");
        return decodeImage(uri);
    });
    borrowing.get_future().wait();
    auto early = tasks.enqueue([&, uri = source.textures[earlyRole].uri] {
        // A prepared worker has no decoder work and must not release a peer's
        // source merely because its own preparation has already finished.
        if (!earlyPrepared) checkPixels(decodeImage(uri));
    });
    early.get();
    require(store.retrieve(source.textures.front().uri, nullptr, nullptr),
            "first finisher released another reader's input");
    gate.open();
    tasks.waitAll();
    auto decoded = late.get();
    sources.release();
    require(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
            "completed scene retained encoded sources");
    checkPixels(decoded); // Owned output survives source cleanup.
}

void checkUnwind(bool workerFails) {
    auto& store = EmbeddedImageStore::instance();
    const auto baselineEntries = store.entryCount(), baselineBytes = store.totalBytes();
    mgfx::core::TaskGraph tasks(2); // Reused after the candidate fails.
    std::promise<void> borrowing;
    std::atomic<bool> finished{false};
    std::future<void> worker;
    std::string sharedUri, unscheduledUri;
    bool failed = false;
    try {
        Scene source;
        sharedUri = image();
        unscheduledUri = image();
        source.textures.emplace_back().uri = sharedUri;
        source.textures.push_back(source.textures.front());
        source.textures.emplace_back().uri = unscheduledUri;
        EmbeddedSceneSourcesGuard sources(source);
        WorkerDrain drain{tasks}; // Must drain BEFORE source cleanup.
        Gate gate;
        worker = tasks.enqueue([&, wait = gate.ready] {
            const std::uint8_t* borrowed = nullptr;
            std::size_t size = 0;
            const bool found = store.retrieve(sharedUri, &borrowed, &size);
            borrowing.set_value();
            wait.wait();
            require(found && size == 16, "unwinding reader lost its input");
            require(std::memcmp(borrowed + 8, pixels.data(), pixels.size()) == 0,
                    "source cleanup preceded worker drain during unwind");
            checkPixels(decodeImage(sharedUri));
            finished = true;
            if (workerFails) throw std::runtime_error("worker failure");
        });
        borrowing.get_future().wait();
        if (workerFails) {
            gate.open();
            tasks.waitAll();
            worker.get();
        } else {
            // Models the host failing before another task can be scheduled.
            throw std::runtime_error("candidate preparation failure");
        }
    } catch (const std::runtime_error& error) {
        failed = std::strcmp(error.what(), workerFails
            ? "worker failure" : "candidate preparation failure") == 0;
    }
    if (worker.valid()) worker.get(); // Surface errors retained by packaged_task.
    require(failed && finished, "candidate failure did not drain its actual reader");
    require(!store.retrieve(sharedUri, nullptr, nullptr) &&
            !store.retrieve(unscheduledUri, nullptr, nullptr),
            "candidate failure leaked shared or never-started sources");
    require(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
            "failed scene retained encoded source storage");
    require(tasks.enqueue([] { return 42; }).get() == 42,
            "candidate failure made the shared task pool unusable");
}

void checkScopedAndIdempotentRelease() {
    auto& store = EmbeddedImageStore::instance();
    const auto baselineEntries = store.entryCount(), baselineBytes = store.totalBytes();
    {
        Scene unrelated;
        unrelated.textures.emplace_back().uri = image();
        EmbeddedSceneSourcesGuard unrelatedSources(unrelated);
        Scene source;
        source.textures.emplace_back().uri = image();
        source.textures.push_back(source.textures.front());
        source.textures.emplace_back().uri = "/not-an-embedded-image";
        {
            EmbeddedSceneSourcesGuard sources(source);
            const auto releasedUri = source.textures.front().uri;
            sources.release();
            require(!store.retrieve(releasedUri, nullptr, nullptr), "explicit release did nothing");
            source.textures.clear();
            source.textures.emplace_back().uri = image();
            EmbeddedSceneSourcesGuard replacementSources(source);
            sources.release();
            require(store.retrieve(source.textures.front().uri, nullptr, nullptr),
                    "disarmed guard released replacement owner's input");
        }
        require(store.retrieve(unrelated.textures.front().uri, nullptr, nullptr),
                "scene cleanup cleared unrelated store entries");
        Scene emptyScene;
        { EmbeddedSceneSourcesGuard empty(emptyScene); }
    }
    require(store.entryCount() == baselineEntries && store.totalBytes() == baselineBytes,
            "scoped guards leaked encoded storage");
}
} // namespace

int main() {
    try {
        checkConcurrentReaders(0, false);
        checkConcurrentReaders(1, false);
        checkConcurrentReaders(0, true);
        checkUnwind(false);
        checkUnwind(true);
        checkScopedAndIdempotentRelease();
        std::puts("embedded scene sources contract: 6 cases passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
