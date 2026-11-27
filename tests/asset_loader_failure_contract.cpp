#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>

#include "assets/ScenePreparation.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/UniversalAssetLoader.h"

namespace {
using namespace mgfx::scene;
enum class Result { ReturnedFailure, ThrownContent, Exhausted };

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct FixtureState {
    Result result = Result::ReturnedFailure;
    std::string lastUri;
};

class FaultLoader final : public IAssetFormatLoader {
public:
    explicit FaultLoader(FixtureState& state) : m_state(state) {}
    std::string_view formatName() const noexcept override { return "FAILURE-FIXTURE"; }
    std::span<const std::string_view> extensions() const noexcept override {
        static constexpr std::array<std::string_view, 1> values{".fault"};
        return values;
    }
    bool canHandle(const AssetHeaderView& header) const noexcept override {
        return header.extensionIs(".fault");
    }
    AssetCapabilityReport staticCapabilities() const noexcept override { return {}; }
    bool load(std::string_view, FormatLoadOutcome& out) override {
        // Publish before failure: exercise the registry's actual rollback,
        // not a test-owned cleanup that could conceal an unreachable entry.
        constexpr std::array<std::uint8_t, 3> bytes{17, 29, 41};
        auto& texture = out.scene.textures.emplace_back();
        texture.uri = EmbeddedImageStore::instance().store("image/x-failure-fixture",
                                                         bytes.data(), bytes.size());
        m_state.lastUri = texture.uri;
        if (m_state.result == Result::Exhausted) throw std::bad_alloc();
        if (m_state.result == Result::ThrownContent) throw std::runtime_error("content probe");
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error, "ordinary failed import"});
        out.success = false;
        return false;
    }
private:
    FixtureState& m_state;
};

void requireRetainedSource(const std::string& uri) {
    const std::uint8_t* bytes = nullptr;
    std::size_t size = 0;
    require(EmbeddedImageStore::instance().retrieve(uri, &bytes, &size) &&
            size == 3 && bytes[0] == 17 && bytes[1] == 29 && bytes[2] == 41,
            "failure damaged unrelated/returned source bytes");
}

void checkFailedOutcomeOwnership(UniversalAssetLoader& loader, FixtureState& state,
                                 const std::string& path, const std::string& unrelated) {
    auto& store = EmbeddedImageStore::instance();
    const auto entries = store.entryCount();
    const auto bytes = store.totalBytes();
    for (const auto result : {Result::ReturnedFailure, Result::ThrownContent}) {
        state.result = result;
        {
            auto outcome = loader.loadAsset(path);
            mdojo::EmbeddedSceneSourcesGuard returnedOwner(outcome.scene);
            require(!outcome.success && !outcome.diagnostics.empty() && loader.cacheSize() == 0,
                    "ordinary failure changed outcome/cache policy");
            require(store.entryCount() == entries + 1 && store.totalBytes() == bytes + 3,
                    "failed outcome did not transfer partial-scene source ownership");
            requireRetainedSource(state.lastUri);
            requireRetainedSource(unrelated);
        }
        require(store.entryCount() == entries && store.totalBytes() == bytes,
                "returned partial-scene owner leaked sources");
    }
}

void checkResourceFailure(UniversalAssetLoader& loader, FixtureState& state,
                          const std::string& path, const std::string& unrelated) {
    auto& store = EmbeddedImageStore::instance();
    const auto entries = store.entryCount();
    const auto bytes = store.totalBytes();
    state.result = Result::Exhausted;
    for (int iteration = 0; iteration < 3; ++iteration) {
        for (const bool cached : {false, true}) {
            bool propagated = false;
            try {
                auto outcome = cached ? loader.loadAsset(path) : loader.loadAssetUncached(path);
                // Clean an unexpectedly returned value without concealing the
                // failed propagation assertion or testing a new owner policy.
                mdojo::EmbeddedSceneSourcesGuard unexpectedOwner(outcome.scene);
            } catch (const std::bad_alloc&) {
                propagated = true;
            }
            require(propagated, "registry converted memory exhaustion into ordinary bad content");
            require(store.entryCount() == entries && store.totalBytes() == bytes &&
                    !store.retrieve(state.lastUri, nullptr, nullptr) && loader.cacheSize() == 0,
                    "resource-failure unwind leaked sources or admitted failed content");
            requireRetainedSource(unrelated);
        }
    }
}

void checkReadyFuture(UniversalAssetLoader& loader, FixtureState& state,
                      const std::string& path, const std::string& unrelated) {
    auto& store = EmbeddedImageStore::instance();
    const auto entries = store.entryCount();
    const auto bytes = store.totalBytes();
    state.result = Result::Exhausted;
    std::future<FormatLoadOutcome> future;
    bool threwBeforeFuture = false;
    try {
        future = loader.loadAssetAsync(path);
    } catch (const std::bad_alloc&) {
        threwBeforeFuture = true;
    }
    require(!threwBeforeFuture && future.valid(), "async load fault escaped before ready future delivery");
    require(future.wait_for(std::chrono::seconds(0)) == std::future_status::ready,
            "fallback async result was not immediately ready");
    bool propagated = false;
    try {
        auto outcome = future.get();
        mdojo::EmbeddedSceneSourcesGuard unexpectedOwner(outcome.scene);
    } catch (const std::bad_alloc&) {
        propagated = true;
    }
    require(propagated && store.entryCount() == entries && store.totalBytes() == bytes &&
            !store.retrieve(state.lastUri, nullptr, nullptr), "future lost resource failure or rollback");
    requireRetainedSource(unrelated);

    state.result = Result::ReturnedFailure;
    {
        auto outcome = loader.loadAssetAsync(path).get();
        mdojo::EmbeddedSceneSourcesGuard returnedOwner(outcome.scene);
        require(!outcome.success && !outcome.diagnostics.empty(), "ordinary async failure became exception");
        requireRetainedSource(state.lastUri);
    }
    require(store.entryCount() == entries && store.totalBytes() == bytes,
            "ordinary async result leaked its partial scene");
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::filesystem::path root = argc > 1 ? argv[1] :
            "build/audit/asset-loader-failure-contract";
        std::filesystem::create_directories(root);
        const auto path = (root / "owned.fault").string();
        {
            std::ofstream file(path);
            file << "failure-fixture\n";
            require(file.good(), "could not write dispatch fixture");
        }
        auto& store = EmbeddedImageStore::instance();
        const auto entries = store.entryCount();
        const auto bytes = store.totalBytes();
        Scene retained;
        constexpr std::array<std::uint8_t, 3> retainedBytes{17, 29, 41};
        retained.textures.emplace_back().uri = store.store("image/x-retained",
            retainedBytes.data(), retainedBytes.size());
        mdojo::EmbeddedSceneSourcesGuard retainedOwner(retained);
        const auto unrelated = retained.textures[0].uri;
        FixtureState state;
        UniversalAssetLoader loader;
        loader.registerFormatLoader(std::make_unique<FaultLoader>(state));
        checkFailedOutcomeOwnership(loader, state, path, unrelated);
        checkResourceFailure(loader, state, path, unrelated);
        checkReadyFuture(loader, state, path, unrelated);
        retainedOwner.release();
        require(store.entryCount() == entries && store.totalBytes() == bytes,
                "contract did not restore store baseline");
        std::puts("asset loader failure contract ok");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
