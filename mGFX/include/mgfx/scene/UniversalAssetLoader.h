#pragma once
//
// mgfx/scene/UniversalAssetLoader.h — Strategy/registry orchestrator.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// The single entry point callers use:
//
//     mgfx::scene::UniversalAssetLoader loader;
//     loader.registerFormatLoader(std::make_unique<gltf::GLTFLoader>());
//     loader.registerFormatLoader(std::make_unique<usd::USDLoader>());
//
//     auto result = loader.loadAsset("Drone.glb");
//     if (result.success) engine.adopt(result.scene);
//
// The orchestrator is dumb on purpose — it only does five things:
//
//   1. Read the first 16 bytes of the file (header sniff)
//   2. Find the loader whose `canHandle` returns true
//   3. Call its `load(path, outcome)` inside a try/catch: ordinary content
//      failures return outcomes; allocation failure propagates after cleanup
//   4. Run AssetCapabilityGate + AssetValidation on the produced Scene
//   5. Insert source-reusable scenes into the LRU cache; return
//
// LRU cache:
//   Keyed by canonical (absolute, lexically_normal) file path. Capacity is
//   small (8 by default) — assets are large and we don't want to pin
//   gigabytes of GPU-bound bytes in host memory. Eviction is least-recently-
//   loaded; cache hits skip every step and return a value copy of the cached
//   Scene. Geometry/material vectors are copied; immutable prepared texture
//   payloads retain shared pointer identity.
//
//   A scene containing any `embedded://` texture without a prepared payload
//   bypasses insertion. Its encoded store entries belong to the returned source
//   owner and can be released during preparation/adoption. Keeping URI copies
//   in the LRU would create stale hits. Mixed prepared/unprepared scenes also
//   bypass insertion without evicting reusable content. External file paths and
//   textureless scenes keep caching; freshness still requires explicit reload.
//   Cache publication stages a complete value/list node before changing the
//   locked index. Allocation failure retains prior entries; concurrent misses
//   for one key keep the first published entry and return independent outcomes.
//
//   The cache is opt-out: `loadAssetUncached` skips it entirely (used by
//   reload-on-disk-change watchers).
// ───────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "mgfx/scene/IAssetFormatLoader.h"
#include <future>

namespace mgfx::core {
class TaskGraph;
}

namespace mgfx::scene {

class UniversalAssetLoader {
public:
    struct Config {
        // Maximum number of distinct asset paths to keep cached. Anything
        // larger than this evicts least-recently-used. 0 disables caching.
        std::size_t cacheCapacity = 8;

        // If true, validation errors abort the load (FormatLoadOutcome
        // .success = false). If false, errors are logged but the scene
        // is still returned. Default: true (strict).
        bool abortOnValidationError = true;

        // Optional borrowed task graph for async loading. The graph must remain
        // available for dispatch, and this loader must outlive dispatched tasks.
        core::TaskGraph* taskGraph = nullptr;
    };

    UniversalAssetLoader() = default;
    explicit UniversalAssetLoader(Config cfg) : m_cfg(cfg) {}

    // Register a concrete loader. First-registered-wins on canHandle ties,
    // but in practice the format sniffs are mutually exclusive.
    void registerFormatLoader(std::unique_ptr<IAssetFormatLoader> loader);

    // Cache-aware load. Returns by value; consumable embedded sources bypass
    // insertion, and their cleanup remains the returned owner's obligation.
    // A format's bad_alloc propagates after rollback, never as failed content.
    FormatLoadOutcome loadAsset(std::string_view path);

    // TaskGraph load, or immediately ready future without a TaskGraph. Once
    // dispatched, load exceptions are delivered by future::get in both paths;
    // allocation/scheduling failure before dispatch may still throw directly.
    // Tasks borrow this loader. Quiesce producers and drain/join their TaskGraph
    // before destroying the loader; a returned future does not own the loader.
    // Configure/register format loaders before dispatch. Concurrent misses may
    // call the selected format loader in parallel; it must support that use.
    std::future<FormatLoadOutcome> loadAssetAsync(std::string_view path);

    // Cache-bypass load. Use when you know the file changed on disk.
    FormatLoadOutcome loadAssetUncached(std::string_view path);

    // Drop one cached entry by path (or all entries with empty path).
    void invalidate(std::string_view path = {});

    // Diagnostics
    std::size_t cacheSize() const noexcept;
    std::size_t registeredLoaderCount() const noexcept;

private:
    // Internal — owns the dispatch + validation + caching logic.
    FormatLoadOutcome runLoaders(std::string_view path);
    IAssetFormatLoader* selectLoader(const AssetHeaderView& header) const;

    Config                                                m_cfg;
    std::vector<std::unique_ptr<IAssetFormatLoader>>      m_loaders;

    // LRU cache: list keeps order (front = most recent), map indexes into it.
    struct CacheNode { std::string key; FormatLoadOutcome value; };
    mutable std::mutex                                    m_mutex;
    std::list<CacheNode>                                  m_lru;
    std::unordered_map<std::string,
                        std::list<CacheNode>::iterator>   m_index;
};

}  // namespace mgfx::scene
