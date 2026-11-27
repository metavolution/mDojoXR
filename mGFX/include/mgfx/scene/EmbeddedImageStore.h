#pragma once
//
// mgfx/scene/EmbeddedImageStore.h — encoded GLB / USDZ image handoff.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// glTF binary (`.glb`) and USDZ archives ship texture bytes *inside* the
// asset file. The naive path is to base64-encode them as data URIs and let
// the texture loader decode the base64 back to bytes — the legacy code did
// this and paid 26+ seconds for an 87 MB Drone GLB. The win is obvious:
// hand the raw compressed bytes to stbi_load_from_memory directly.
//
// EmbeddedImageStore is the side-channel that makes that possible:
//
//   1. The loader (GLTFLoader / USDLoader) calls `store(mime, bytes, size)`
//      and gets back a synthetic URI like `embedded://17`.
//   2. The TextureSource emitted in the Scene carries that URI.
//   3. CPU preparation (or GPU adoption) calls `acquire(uri)` and decodes
//      the retained bytes into owned image/payload data.
//   4. The source owner calls `release(uri)` after ALL readers finish,
//      including rejected preparation. The URI remains provenance afterward.
//
// Why a singleton instead of plumbing a context object through?
//   The producer (loader) and consumer (texture cache) live in different
//   subsystems with no natural "context" between them — the URI string is
//   the natural dependency. A singleton + URI hand-off is the smallest
//   possible coupling. The legacy code did this for the same reason.
//
// Thread safety:
//   Map operations are serialized. An acquired entry remains alive after
//   `release` or `clear`. The legacy `retrieve` returns a borrowed pointer;
//   its caller must ensure the entry is not released while the pointer is used.
// ───────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mgfx::scene {

struct EmbeddedImageData {
    std::string mimeType;
    std::vector<std::uint8_t> bytes;
};

class EmbeddedImageStore {
public:
    using ImageData = EmbeddedImageData;

    static EmbeddedImageStore& instance() noexcept {
        static EmbeddedImageStore s;
        return s;
    }

    // Stores a copy of `data[..size]` and returns a synthetic URI.
    // `mimeType` is preserved (used by stbi to disambiguate JPEG vs PNG
    // when the magic isn't sufficient — rarely needed in practice).
    std::string store(std::string mimeType,
                       const void* data,
                       std::size_t size) {
        std::scoped_lock lock(m_mutex);
        if (m_nextId == kInvalidId) {
            throw std::overflow_error("embedded image ID space exhausted");
        }
        const std::uint64_t id = m_nextId++;
        // Build every allocating part before publishing the entry. If URI or
        // byte allocation fails, no unreachable image remains in the store.
        std::string uri = "embedded://" + std::to_string(id);
        ImageData e;
        e.mimeType = std::move(mimeType);
        e.bytes.resize(size);
        if (size != 0) std::memcpy(e.bytes.data(), data, size);
        auto entry = std::make_shared<const ImageData>(std::move(e));
        m_entries.emplace(id, std::move(entry));
        m_totalBytes += size;
        return uri;
    }

    // A successful lease retains immutable bytes independently of registration.
    // A release before acquisition is still a miss.
    [[nodiscard]] std::shared_ptr<const ImageData> acquire(std::string_view uri) const {
        const std::uint64_t id = parseId(uri);
        if (id == kInvalidId) return {};
        std::scoped_lock lock(m_mutex);
        auto it = m_entries.find(id);
        return it == m_entries.end() ? nullptr : it->second;
    }

    // Returns true and fills out parameters on hit; returns false on miss
    // (unknown URI or already-released). The returned pointer is borrowed;
    // callers must keep the registration alive while using it.
    bool retrieve(std::string_view uri,
                   const std::uint8_t** outData,
                   std::size_t* outSize,
                   std::string* outMimeType = nullptr) const {
        const std::uint64_t id = parseId(uri);
        if (id == kInvalidId) return false;
        std::scoped_lock lock(m_mutex);
        auto it = m_entries.find(id);
        if (it == m_entries.end()) return false;
        if (outData) *outData = it->second->bytes.data();
        if (outSize) *outSize = it->second->bytes.size();
        if (outMimeType) *outMimeType = it->second->mimeType;
        return true;
    }

    // Drops one entry. Stale `retrieve` returns false rather than hitting
    // a recycled ID (we never reuse IDs; the counter is monotonic).
    void release(std::string_view uri) {
        const std::uint64_t id = parseId(uri);
        if (id == kInvalidId) return;
        std::scoped_lock lock(m_mutex);
        auto it = m_entries.find(id);
        if (it == m_entries.end()) return;
        m_totalBytes -= it->second->bytes.size();
        m_entries.erase(it);
    }

    // Administrative process-wide reset. Borrowed readers must have stopped;
    // acquired entries remain alive. Normal cleanup releases only its own URIs.
    void clear() {
        std::scoped_lock lock(m_mutex);
        m_entries.clear();
        m_totalBytes = 0;
        // ID counter intentionally NOT reset — guarantees URI uniqueness
        // across the process lifetime.
    }

    // These counters describe registered entries, excluding released entries
    // still retained by acquired leases.
    std::size_t entryCount() const noexcept {
        std::scoped_lock lock(m_mutex);
        return m_entries.size();
    }

    std::size_t totalBytes() const noexcept {
        std::scoped_lock lock(m_mutex);
        return m_totalBytes;
    }

private:
    EmbeddedImageStore() = default;

    static constexpr std::uint64_t kInvalidId = ~std::uint64_t{0};

    static std::uint64_t parseId(std::string_view uri) {
        constexpr std::string_view kScheme = "embedded://";
        if (uri.size() <= kScheme.size()) return kInvalidId;
        if (uri.substr(0, kScheme.size()) != kScheme) return kInvalidId;
        std::uint64_t id = 0;
        for (std::size_t i = kScheme.size(); i < uri.size(); ++i) {
            const char c = uri[i];
            if (c < '0' || c > '9') return kInvalidId;
            const auto digit = static_cast<std::uint64_t>(c - '0');
            // Check before arithmetic: malformed URI digits must not wrap to
            // another asset's live entry. The all-ones ID is reserved invalid.
            if (id > (kInvalidId - 1 - digit) / 10) return kInvalidId;
            id = id * 10 + digit;
        }
        return id;
    }

    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<const ImageData>> m_entries;
    std::uint64_t m_nextId = 0;
    std::size_t m_totalBytes = 0;
};

}  // namespace mgfx::scene
