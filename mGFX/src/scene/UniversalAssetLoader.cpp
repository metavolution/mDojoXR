// mgfx/src/scene/UniversalAssetLoader.cpp — see header for design.
//
// Read-16-bytes / pick-loader / call-load / gate / validate / cache.

#include "mgfx/scene/UniversalAssetLoader.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <new>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/core/Log.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/BoundaryDropLogger.h"
#include "mgfx/scene/GeometryProcessing.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"

namespace mgfx::scene {

namespace fs = std::filesystem;

namespace {

std::string lowercaseExtension(const std::string& path) {
    const auto p   = fs::path(path);
    auto       ext = p.extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

// Canonical key for the LRU cache. Best effort — falls back to the input
// path if canonicalize fails (e.g. file doesn't exist yet on a watch).
std::string canonicalKey(std::string_view path) {
    std::error_code ec;
    auto p = fs::weakly_canonical(fs::path(std::string(path)), ec);
    return ec ? std::string(path) : p.string();
}

// Read up to 16 bytes from the file head. Returns empty span on read fail.
std::vector<std::uint8_t> readHeaderBytes(const std::string& path) {
    std::vector<std::uint8_t> buf;
    std::ifstream f(path, std::ios::binary);
    if (!f) return buf;
    buf.resize(kHeaderSniffBytes);
    f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const auto got = static_cast<std::size_t>(f.gcount());
    buf.resize(got);
    return buf;
}

int rolePriority(TextureSource::Role role) noexcept {
    switch (role) {
        case TextureSource::Role::Normal:     return 5;
        case TextureSource::Role::Anisotropy: return 4;
        case TextureSource::Role::ScalarData: return 3;
        case TextureSource::Role::LinearColor:return 2;
        case TextureSource::Role::Color:      return 1;
    }
    return 0;
}

void markTextureRole(Scene& scene, TextureIndex idx, TextureSource::Role role) {
    if (idx == kNoTexture || idx < 0) return;
    const auto u = static_cast<std::size_t>(idx);
    if (u >= scene.textures.size()) return;
    if (rolePriority(role) > rolePriority(scene.textures[u].role)) {
        scene.textures[u].role = role;
    }
}

void inferTextureRolesFromMaterials(Scene& scene) {
    for (const auto& mat : scene.materials) {
        markTextureRole(scene, mat.baseColor, TextureSource::Role::Color);
        markTextureRole(scene, mat.emissive, TextureSource::Role::Color);
        markTextureRole(scene, mat.specularColorTex, TextureSource::Role::Color);
        markTextureRole(scene, mat.sheenColorTex, TextureSource::Role::Color);

        markTextureRole(scene, mat.metallicRoughness, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.occlusion, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.transmissionTex, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.specularTex, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.thicknessTex, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.iridescenceTex, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.iridescenceThicknessTex, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.sheenRoughnessTex, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.clearcoatTex, TextureSource::Role::ScalarData);
        markTextureRole(scene, mat.clearcoatRoughnessTex, TextureSource::Role::ScalarData);

        markTextureRole(scene, mat.normal, TextureSource::Role::Normal);
        markTextureRole(scene, mat.clearcoatNormalTex, TextureSource::Role::Normal);
        markTextureRole(scene, mat.anisotropyTex, TextureSource::Role::Anisotropy);
    }
}

}  // anonymous namespace

void UniversalAssetLoader::registerFormatLoader(std::unique_ptr<IAssetFormatLoader> loader) {
    if (!loader) return;
    log::info("ASSET", "registered loader: %.*s",
              static_cast<int>(loader->formatName().size()), loader->formatName().data());
    m_loaders.push_back(std::move(loader));
}

IAssetFormatLoader* UniversalAssetLoader::selectLoader(const AssetHeaderView& header) const {
    // First-registered-wins. Format magic is mutually exclusive in practice
    // (glTF "glTF" vs USDC "PXR-USDC" vs USDA "#usda" vs ZIP "PK\x03\x04"),
    // so the registration order doesn't matter for real files.
    for (const auto& l : m_loaders) {
        if (l->canHandle(header)) return l.get();
    }
    return nullptr;
}

FormatLoadOutcome UniversalAssetLoader::loadAsset(std::string_view path) {
    if (m_cfg.cacheCapacity == 0) return loadAssetUncached(path);

    const auto key = canonicalKey(path);
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_index.find(key);
        if (it != m_index.end()) {
            // Move to front (most-recently-used).
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            log::info("ASSET", "cache hit: %s", key.c_str());
            return it->second->value;
        }
    }

    auto outcome = loadAssetUncached(path);
    if (!outcome.success) return outcome;

    // Encoded embedded entries are consumed/released by the returned owner.
    // Caching a Scene copy would leave a later hit borrowing stale URI bytes.
    // Prepared payloads own immutable bytes even when their URI is provenance.
    // Reject the whole candidate before eviction so mixed scenes cannot displace
    // useful cached content or share only part of their source ownership.
    if (std::any_of(outcome.scene.textures.begin(), outcome.scene.textures.end(),
                    [](const TextureSource& texture) {
                        return !texture.preparedPayload && texture.uri.starts_with("embedded://");
                    })) {
        return outcome;
    }

    // A failed cache copy/publication returns no Scene to own these inputs.
    // Keep the same scoped cleanup policy as uncached import and adoption.
    EmbeddedSceneSourcesGuard returnedSources(outcome.scene);

    // Build the fallible value copy and list node without changing the cache
    // or holding its lock. Splicing later preserves this node's iterator, so
    // the map can admit it before a no-throw list/eviction commit.
    std::list<CacheNode> candidate;
    candidate.push_front({key, outcome});

    std::scoped_lock lock(m_mutex);
    // Loading runs outside the lock. Another miss for this path may already
    // have published; retain that cache entry and return our independent load.
    if (auto existing = m_index.find(key); existing != m_index.end()) {
        m_lru.splice(m_lru.begin(), m_lru, existing->second);
        returnedSources.dismiss();
        return outcome;
    }

    // A custom log sink may throw. Emit before publication/eviction so that
    // diagnostics cannot strand a partial cache generation either.
    if (m_lru.size() == m_cfg.cacheCapacity) {
        log::info("ASSET", "cache eviction candidate (LRU): %s", m_lru.back().key.c_str());
    }
    m_index.emplace(candidate.front().key, candidate.begin());
    m_lru.splice(m_lru.begin(), candidate);
    if (m_lru.size() > m_cfg.cacheCapacity) {
        m_index.erase(m_lru.back().key);
        m_lru.pop_back();
    }
    returnedSources.dismiss(); // Caller receives encoded-source cleanup.
    return outcome;
}

std::future<FormatLoadOutcome> UniversalAssetLoader::loadAssetAsync(std::string_view path) {
    if (m_cfg.taskGraph) {
        std::string p(path);
        return m_cfg.taskGraph->enqueue([this, p]() {
            return this->loadAsset(p);
        });
    } else {
        std::promise<FormatLoadOutcome> p;
        auto future = p.get_future();
        try {
            p.set_value(this->loadAsset(path));
        } catch (...) {
            // The ready fallback has the same load-error delivery contract as
            // TaskGraph's packaged task. Setup errors still escape before it.
            p.set_exception(std::current_exception());
        }
        return future;
    }
}

FormatLoadOutcome UniversalAssetLoader::loadAssetUncached(std::string_view path) {
    return runLoaders(path);
}

FormatLoadOutcome UniversalAssetLoader::runLoaders(std::string_view path) {
    FormatLoadOutcome outcome;
    const std::string sPath(path);

    // 1. Existence check — better diagnostic than a generic "load failed".
    std::error_code ec;
    if (!fs::exists(sPath, ec) || ec) {
        outcome.diagnostics.push_back({
            LoadDiagnostic::Severity::Error,
            "file does not exist: " + sPath
        });
        log::error("ASSET", "file does not exist: %s", sPath.c_str());
        return outcome;
    }

    // 2. Header sniff (16 bytes max). Empty header is fine — canHandle may
    //    still claim based on extension.
    const auto headerBytes = readHeaderBytes(sPath);
    const auto extLower    = lowercaseExtension(sPath);
    AssetHeaderView header{
        .bytes          = std::span<const std::uint8_t>(headerBytes.data(), headerBytes.size()),
        .path           = sPath,
        .extensionLower = extLower,
    };

    // 3. Pick a loader.
    auto* loader = selectLoader(header);
    if (!loader) {
        outcome.diagnostics.push_back({
            LoadDiagnostic::Severity::Error,
            "no registered loader claims this file (header sniff inconclusive)"
        });
        log::error("ASSET", "no loader for %s (ext=%s)",
                   sPath.c_str(), extLower.empty() ? "(none)" : extLower.c_str());
        return outcome;
    }

    log::info("ASSET", "loading %s via %.*s",
              sPath.c_str(),
              static_cast<int>(loader->formatName().size()),
              loader->formatName().data());

    // Once a format publishes texture URIs, this outcome owns them until the
    // complete validation/evidence boundary returns. Scene destruction alone
    // does not release the process-wide encoded-image store.
    EmbeddedSceneSourcesGuard encodedSources(outcome.scene);

    // 4. Ordinary content failures use outcomes. Resource exhaustion cannot
    //    become optional-content fallback: rethrow before diagnostic allocation
    //    and let the existing source rollback unwind this unpublished import.
    try {
        const bool ok = loader->load(sPath, outcome);
        outcome.success = outcome.success && ok;
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& e) {
        outcome.success = false;
        outcome.diagnostics.push_back({
            LoadDiagnostic::Severity::Error,
            std::string("loader threw across IAssetFormatLoader boundary: ") + e.what()
        });
        log::error("ASSET", "loader threw: %s", e.what());
    } catch (...) {
        outcome.success = false;
        outcome.diagnostics.push_back({
            LoadDiagnostic::Severity::Error,
            "loader threw across IAssetFormatLoader boundary (unknown exception)"
        });
        log::error("ASSET", "loader threw unknown exception");
    }

    if (!outcome.success) {
        log::error("ASSET", "loader returned failure for %s", sPath.c_str());
        encodedSources.dismiss(); // Caller receives any partial scene ownership.
        return outcome;
    }

    // Stamp the source path on the scene if the loader didn't.
    if (outcome.scene.sourcePath.empty()) outcome.scene.sourcePath = sPath;

    inferTextureRolesFromMaterials(outcome.scene);

    // Render-geometry repair sits at the loader boundary, before capability
    // gating and validation. This keeps Engine::adopt's Vulkan upload path
    // single-purpose while ensuring every registered loader produces stable
    // normals/tangents for the shader TBN path.
    prepareSceneGeometryForRendering(outcome.scene, &outcome.extractedCapabilities);

    // 5. Capability gate (under-claim diagnostic).
    AssetCapabilityGate::check(loader->formatName(),
                                outcome.scene.sourcePath,
                                loader->staticCapabilities(),
                                outcome.extractedCapabilities);

    // 6. Validation sweep.
    const auto report = validateScene(outcome.scene);
    if (m_cfg.abortOnValidationError && report.hasErrors()) {
        outcome.success = false;
        outcome.diagnostics.push_back({
            LoadDiagnostic::Severity::Error,
            "validation produced " + std::to_string(report.errorCount()) +
            " error(s); engine refused the scene"
        });
        log::error("ASSET", "validation aborted load of %s", sPath.c_str());
    }

    // 7. End-of-load boundary-drop summary line.
    BoundaryDropLogger::instance().summarizeAsset(outcome.scene.sourcePath);

    encodedSources.dismiss();
    return outcome;
}

void UniversalAssetLoader::invalidate(std::string_view path) {
    std::scoped_lock lock(m_mutex);
    if (path.empty()) {
        m_lru.clear();
        m_index.clear();
        log::info("ASSET", "cache cleared");
        return;
    }
    const auto key = canonicalKey(path);
    auto it = m_index.find(key);
    if (it == m_index.end()) return;
    m_lru.erase(it->second);
    m_index.erase(it);
    log::info("ASSET", "cache invalidated: %s", key.c_str());
}

std::size_t UniversalAssetLoader::cacheSize() const noexcept {
    std::scoped_lock lock(m_mutex);
    return m_lru.size();
}

std::size_t UniversalAssetLoader::registeredLoaderCount() const noexcept {
    return m_loaders.size();
}

}  // namespace mgfx::scene
