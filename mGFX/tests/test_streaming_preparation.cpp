#include "../demo/streaming_showcase/PreparedChunk.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/scene/EmbeddedImageStore.h"

#include <chrono>
#include <cmath>
#include <future>
#include <iostream>
#include <memory>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace mgfx;
using namespace std::chrono_literals;
using streaming_showcase::prepareChunk;
using streaming_showcase::PreparationPhase;
using streaming_showcase::PreparationProgress;
using streaming_showcase::preparationFailureMessage;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Gate {
    std::promise<void> promise;
    std::shared_future<void> future = promise.get_future().share();
    bool opened = false;
    void open() {
        if (!opened) { opened = true; promise.set_value(); }
    }
    ~Gate() { open(); }
};

// Declared after the pool, so exceptions release blocked work before joining.
struct OpenOnExit {
    Gate& gate;
    ~OpenOnExit() { gate.open(); }
};

enum class Mode { Success, Empty, Failure, ThrowOrdinary, ThrowAllocation };
struct State {
    Mode mode = Mode::Success;
    Gate* gate = nullptr;
    std::promise<std::string> published;
    std::string uri;
    std::string observedPath;
};

class TestLoader final : public scene::IAssetFormatLoader {
public:
    explicit TestLoader(State& state) : state_(state) {}
    std::string_view formatName() const noexcept override { return "stream-fixture"; }
    std::span<const std::string_view> extensions() const noexcept override { return {}; }
    bool canHandle(const scene::AssetHeaderView&) const noexcept override { return true; }
    scene::AssetCapabilityReport staticCapabilities() const noexcept override { return {}; }

    bool load(std::string_view path, scene::FormatLoadOutcome& out) override {
        state_.observedPath = path;
        auto& store = scene::EmbeddedImageStore::instance();
        constexpr unsigned char bytes[] = {1, 2, 3, 4};
        out.scene.textures.resize(2);
        state_.uri = store.store("application/test", bytes, sizeof(bytes));
        out.scene.textures[0].uri = state_.uri;
        out.scene.textures[1].uri = state_.uri; // duplicate references share one registration
        state_.published.set_value(state_.uri);
        if (state_.gate) state_.gate->future.wait();
        if (state_.mode == Mode::ThrowAllocation) throw std::bad_alloc();
        if (state_.mode == Mode::ThrowOrdinary) throw std::runtime_error("injected loader failure");
        if (state_.mode == Mode::Failure) {
            out.diagnostics.push_back({scene::LoadDiagnostic::Severity::Error, "partial load failure"});
            return false;
        }
        if (state_.mode == Mode::Success) {
            scene::MeshData mesh;
            scene::Vertex a{}, b{}, c{};
            a.position = {-1.0f, -1.0f, 0.0f};
            b.position = {1.0f, -1.0f, 0.0f};
            c.position = {0.0f, 1.0f, 0.0f};
            mesh.vertices = {a, b, c};
            mesh.indices = {0, 1, 2};
            out.scene.meshes.push_back(std::move(mesh));
            out.scene.materials.emplace_back();
            scene::SceneObject object;
            object.mesh = 0;
            object.material = 0;
            out.scene.objects.push_back(object);
        }
        out.success = true;
        return true;
    }
private:
    State& state_;
};

struct Fixture {
    scene::EmbeddedImageStore& store = scene::EmbeddedImageStore::instance();
    std::size_t original = store.entryCount();
    std::string sentinel;
    Fixture() {
        constexpr unsigned char byte = 42;
        sentinel = store.store("application/test", &byte, 1);
    }
    ~Fixture() { store.release(sentinel); }
    void checkClean() const {
        require(store.entryCount() == original + 1, "prepared source registration leaked");
        require(static_cast<bool>(store.acquire(sentinel)), "unrelated source was released");
    }
};

std::unique_ptr<scene::UniversalAssetLoader> makeLoader(State& state) {
    auto loader = std::make_unique<scene::UniversalAssetLoader>(
        scene::UniversalAssetLoader::Config{.cacheCapacity = 0});
    loader->registerFormatLoader(std::make_unique<TestLoader>(state));
    return loader;
}

// Observe queued, running and completed-but-unconsumed work from the real pool.
void successfulLifetime(const std::string& path, Fixture& fixture) {
    State state;
    Gate queuedGate, loadGate;
    state.gate = &loadGate;
    auto published = state.published.get_future();
    auto loader = makeLoader(state);
    PreparationProgress progress;
    core::TaskGraph worker(1);
    OpenOnExit releaseQueued{queuedGate}, releaseLoad{loadGate};
    std::promise<void> occupied;
    auto occupiedFuture = occupied.get_future();
    auto blocker = worker.enqueue([&] { occupied.set_value(); queuedGate.future.wait(); });
    const bool started = occupiedFuture.wait_for(5s) == std::future_status::ready;
    auto result = worker.enqueue([&] { return prepareChunk(*loader, path, "room", {4.0f, 5.0f, 6.0f}, &progress); });
    const bool queued = result.wait_for(0s) == std::future_status::timeout &&
                        published.wait_for(0s) == std::future_status::timeout &&
                        progress.phase.load(std::memory_order_relaxed) == PreparationPhase::Queued;
    queuedGate.open();
    const bool entered = published.wait_for(5s) == std::future_status::ready;
    const std::string uri = entered ? published.get() : std::string{};
    const bool running = entered && result.wait_for(0s) == std::future_status::timeout &&
                         static_cast<bool>(fixture.store.acquire(uri)) &&
                         progress.phase.load(std::memory_order_relaxed) == PreparationPhase::Loading;
    loadGate.open();
    const bool ready = result.wait_for(5s) == std::future_status::ready;
    blocker.get();
    require(started && queued && entered && running && ready, "queued/running preparation contract failed");
    require(static_cast<bool>(fixture.store.acquire(uri)), "ready result lost its source before consumption");
    auto prepared = result.get();
    require(prepared && prepared->outcome.success && prepared->fit.has_value(), "valid preparation failed");
    require(!prepared->replayBounds, "default preparation measured replay bounds");
    require(progress.phase.load(std::memory_order_relaxed) == PreparationPhase::Ready,
            "successful result did not report Ready");
    require(preparationFailureMessage(*prepared).empty(), "successful preparation reported an error");
    require(state.observedPath == path, "preparation changed the source path");
    // The room label multiplies the unit fit by three. Translation maps the
    // centered triangle to the requested cell; no GPU adoption is involved.
    const auto& fit = *prepared->fit;
    require(std::abs(fit[0][0] - 3.0f) < 1e-5f && std::abs(fit[1][1] - 3.0f) < 1e-5f &&
            std::abs(fit[3][0] - 4.0f) < 1e-5f && std::abs(fit[3][1] - 5.0f) < 1e-5f &&
            std::abs(fit[3][2] - 6.0f) < 1e-5f, "checked fit lost label or placement");

    // Model the immediate receiving cleanup guard on rejection. This is not
    // a call to Engine::adopt or evidence about native upload behavior.
    prepared->sources.dismiss();
    try {
        scene::EmbeddedSceneSourcesGuard receiver(prepared->outcome.scene);
        require(static_cast<bool>(fixture.store.acquire(uri)), "source missing at handoff");
        throw std::runtime_error("receiver rejection");
    } catch (const std::runtime_error& error) {
        require(std::string(error.what()) == "receiver rejection", "handoff observation failed");
    }
    require(!fixture.store.acquire(uri), "receiver rejection retained source");
    prepared.reset();
    fixture.checkClean();
}

void failures(const std::string& path, Fixture& fixture, Mode mode) {
    State state;
    state.mode = mode;
    auto published = state.published.get_future();
    auto loader = makeLoader(state);
    PreparationProgress progress;
    core::TaskGraph worker(1);
    auto future = worker.enqueue([&] { return prepareChunk(*loader, path, "room", {4.0f, 5.0f, 6.0f}, &progress); });
    require(published.wait_for(5s) == std::future_status::ready, "loader did not publish source");
    const auto uri = published.get();
    require(future.wait_for(5s) == std::future_status::ready, "preparation did not finish");
    if (mode == Mode::ThrowAllocation) {
        bool caught = false;
        try { (void)future.get(); } catch (const std::bad_alloc&) { caught = true; }
        require(caught, "allocation exception was not preserved");
        require(!fixture.store.acquire(uri), "allocation rollback left a source registered");
    } else {
        auto prepared = future.get();
        require(prepared && fixture.store.acquire(uri), "returned result lost partial source");
        if (mode == Mode::Empty) {
            require(prepared->outcome.success && !prepared->fit &&
                    prepared->fit.error() == scene::asset_inspect::AutoFitError::EmptyGeometry,
                    "empty scene did not fail checked fit");
            require(preparationFailureMessage(*prepared) ==
                    scene::asset_inspect::autoFitErrorMessage(scene::asset_inspect::AutoFitError::EmptyGeometry),
                    "fit failure did not report its typed explanation");
        } else {
            require(!prepared->outcome.success && !prepared->fit &&
                    !prepared->outcome.diagnostics.empty(), "failure outcome lost diagnostics");
            const auto& diagnostic = prepared->outcome.diagnostics.back();
            const auto expected = mode == Mode::Failure ? "partial load failure" : "injected loader failure";
            require(diagnostic.severity == scene::LoadDiagnostic::Severity::Error &&
                    diagnostic.message.find(expected) != std::string::npos,
                    "wrong loader failure diagnostic");
            require(preparationFailureMessage(*prepared).find(expected) != std::string::npos,
                    "failure explanation dropped loader diagnostics");
        }
        prepared.reset();
        require(!fixture.store.acquire(uri), "discarded failure retained source");
    }
    require(progress.phase.load(std::memory_order_relaxed) == PreparationPhase::Failed,
            "failed preparation or propagated exception did not report Failed");
    fixture.checkClean();
}

void replayBoundsPreparation(const std::string& path, Fixture& fixture) {
    {
        State state;
        auto loader = makeLoader(state);
        PreparationProgress progress;
        core::TaskGraph worker(1);
        auto result = worker.enqueue([&] {
            return prepareChunk(*loader, path, "room", {4.0f, 5.0f, 6.0f}, &progress, true);
        });
        auto prepared = result.get();
        require(prepared && prepared->replayBounds.has_value(), "enabled preparation omitted replay bounds");
        const auto& bounds = *prepared->replayBounds;
        require(std::abs(bounds.minimum[0] - 1.0) < 1e-5 && std::abs(bounds.maximum[0] - 7.0) < 1e-5 &&
                std::abs(bounds.minimum[1] - 2.0) < 1e-5 && std::abs(bounds.maximum[1] - 8.0) < 1e-5 &&
                std::abs(bounds.minimum[2] - 6.0) < 1e-5 && std::abs(bounds.maximum[2] - 6.0) < 1e-5,
                "replay bounds did not include fit and placement");
        require(progress.phase.load(std::memory_order_relaxed) == PreparationPhase::Ready,
                "bounds preparation did not report Ready");
    }
    fixture.checkClean();
    {
        State state;
        auto published = state.published.get_future();
        auto loader = makeLoader(state);
        PreparationProgress progress;
        core::TaskGraph worker(1);
        auto result = worker.enqueue([&] {
            return prepareChunk(*loader, path, "room", {std::numeric_limits<float>::infinity(), 0, 0},
                                &progress, true);
        });
        const auto uri = published.get();
        bool caught = false;
        try { (void)result.get(); }
        catch (const std::runtime_error& error) {
            caught = std::string(error.what()).find("failed to measure replay bounds") != std::string::npos;
        }
        require(caught, "bounds failure lacked an explicit diagnostic");
        require(progress.phase.load(std::memory_order_relaxed) == PreparationPhase::Failed,
                "bounds exception did not report Failed");
        require(!fixture.store.acquire(uri), "bounds exception retained aliased source");
    }
    fixture.checkClean();
}

void diagnosticSelection() {
    using Severity = scene::LoadDiagnostic::Severity;
    streaming_showcase::PreparedChunk prepared;
    require(preparationFailureMessage(prepared) == "asset load failed", "missing load-error fallback");
    prepared.outcome.diagnostics = {{Severity::Info, "source hint"}, {Severity::Error, ""},
        {Severity::Warning, "warning"}, {Severity::Error, "first error"}, {Severity::Error, "later error"}};
    require(preparationFailureMessage(prepared) == "first error", "error diagnostic did not take precedence");
    prepared.outcome.diagnostics = {{Severity::Error, ""}, {Severity::Warning, "warning"},
        {Severity::Info, "source hint"}};
    require(preparationFailureMessage(prepared) == "warning", "nonempty diagnostic fallback was lost");
    prepared.outcome.success = true;
    prepared.fit = std::unexpected(scene::asset_inspect::AutoFitError::NonfinitePosition);
    require(preparationFailureMessage(prepared) ==
            scene::asset_inspect::autoFitErrorMessage(scene::asset_inspect::AutoFitError::NonfinitePosition),
            "successful load with a fit error used unrelated diagnostics");
    prepared.fit = math::mat4(1.0f);
    require(preparationFailureMessage(prepared).empty(), "successful fit retained a failure explanation");
    require(std::string(streaming_showcase::preparationPhaseName(PreparationPhase::Fitting)) == "Fitting",
            "fitting phase is not exposed to observers");
}

void abandonedReady(const std::string& path, Fixture& fixture) {
    State state;
    auto published = state.published.get_future();
    auto loader = makeLoader(state);
    core::TaskGraph worker(1);
    {
        auto future = worker.enqueue([&] { return prepareChunk(*loader, path, "room", {0, 0, 0}); });
        require(published.wait_for(5s) == std::future_status::ready, "ready case did not publish");
        const auto uri = published.get();
        require(future.wait_for(5s) == std::future_status::ready, "ready case did not complete");
        worker.waitAll(); // Release the executor's packaged-task wrapper too.
        require(static_cast<bool>(fixture.store.acquire(uri)), "unconsumed result lost source");
    }
    fixture.checkClean();
}

void abandonedRunning(const std::string& path, Fixture& fixture) {
    State state;
    Gate gate;
    state.gate = &gate;
    auto published = state.published.get_future();
    auto loader = makeLoader(state); // outlives the worker and its borrowed task
    auto worker = std::make_unique<core::TaskGraph>(1);
    OpenOnExit release{gate};
    auto future = worker->enqueue([&] { return prepareChunk(*loader, path, "room", {0, 0, 0}); });
    const bool entered = published.wait_for(5s) == std::future_status::ready;
    const auto uri = entered ? published.get() : std::string{};
    const bool running = entered && future.wait_for(0s) == std::future_status::timeout &&
                         static_cast<bool>(fixture.store.acquire(uri));
    future = {}; // abandon while the worker still owns the running task
    std::promise<void> joining;
    auto joiningFuture = joining.get_future();
    auto shutdown = std::async(std::launch::async, [&worker, &joining] {
        joining.set_value();
        worker.reset();
    });
    // This guard precedes the async future's destructor during unwinding.
    OpenOnExit releaseBeforeShutdownWait{gate};
    const bool started = joiningFuture.wait_for(5s) == std::future_status::ready;
    const bool blocked = started && shutdown.wait_for(30ms) == std::future_status::timeout;
    gate.open(); // Always unblock before assertions or waiting for shutdown.
    shutdown.get();
    require(entered && running && started && blocked, "worker shutdown did not join running preparation");
    require(!fixture.store.acquire(uri), "abandoned running result retained source");
    fixture.checkClean();
}
} // namespace

int main(int argc, char** argv) try {
    require(argc == 2, "expected an existing fixture source path");
    Fixture fixture;
    const std::string path = argv[1];
    diagnosticSelection();
    successfulLifetime(path, fixture);
    replayBoundsPreparation(path, fixture);
    failures(path, fixture, Mode::Failure);
    failures(path, fixture, Mode::Empty);
    failures(path, fixture, Mode::ThrowOrdinary);
    failures(path, fixture, Mode::ThrowAllocation);
    abandonedReady(path, fixture);
    abandonedRunning(path, fixture);
    std::cout << "streaming preparation lifecycle, progress and diagnostics checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "streaming preparation: " << error.what() << '\n';
    return 1;
}
