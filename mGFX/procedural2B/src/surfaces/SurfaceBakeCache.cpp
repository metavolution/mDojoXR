#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace mgfx::procedural2B::surfaces {
namespace {
constexpr std::size_t kMaxKeyBytes = 4096u;
constexpr std::size_t kMaxTextBytes = 512u;
constexpr std::size_t kMaxEntries = 64u;
constexpr std::size_t kInitialKeyReserveBytes = 256u;

[[nodiscard]] std::uint64_t fnv1a64(std::span<const std::uint8_t> bytes) noexcept {
    std::uint64_t h = 14695981039346656037ull;
    for (const std::uint8_t b : bytes) {
        h ^= static_cast<std::uint64_t>(b);
        h *= 1099511628211ull;
    }
    return h;
}
}

void SurfaceBakeKeyBuilder::u32(std::uint32_t value) {
    if (!m_valid || m_bytes.size() > kMaxKeyBytes - 4u) { m_valid = false; return; }
    if (m_bytes.empty()) m_bytes.reserve(kInitialKeyReserveBytes);
    for (unsigned i = 0; i < 4u; ++i) m_bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8u)));
}

void SurfaceBakeKeyBuilder::u64(std::uint64_t value) {
    if (!m_valid || m_bytes.size() > kMaxKeyBytes - 8u) { m_valid = false; return; }
    if (m_bytes.empty()) m_bytes.reserve(kInitialKeyReserveBytes);
    for (unsigned i = 0; i < 8u; ++i) m_bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8u)));
}

void SurfaceBakeKeyBuilder::boolean(bool value) { u32(value ? 1u : 0u); }

void SurfaceBakeKeyBuilder::scalar(float value) {
    if (!std::isfinite(value)) { m_valid = false; return; }
    if (value == 0.0f) value = 0.0f; // Canonicalize -0.0f to +0.0f
    u32(std::bit_cast<std::uint32_t>(value));
}

void SurfaceBakeKeyBuilder::text(std::string_view value) {
    if (!m_valid || value.size() > kMaxTextBytes || value.size() > kMaxKeyBytes - 4u ||
        m_bytes.size() > kMaxKeyBytes - 4u - value.size()) { m_valid = false; return; }
    if (m_bytes.empty()) m_bytes.reserve(std::max(kInitialKeyReserveBytes, 4u + value.size()));
    u32(static_cast<std::uint32_t>(value.size()));
    m_bytes.insert(m_bytes.end(), value.begin(), value.end());
}

std::optional<std::vector<std::uint8_t>> SurfaceBakeKeyBuilder::finish() && {
    if (!m_valid || m_bytes.empty()) return std::nullopt;
    return std::move(m_bytes);
}

SurfaceBakeCache::SurfaceBakeCache(std::size_t capacityBytes, std::size_t maxEntries)
    : m_capacityBytes(capacityBytes), m_maxEntries(std::min(maxEntries, kMaxEntries)) {}

std::optional<BakedTextureSet> SurfaceBakeCache::find(std::span<const std::uint8_t> key) {
    if (key.empty() || key.size() > kMaxKeyBytes) return std::nullopt;
    const std::uint64_t h = fnv1a64(key);
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        if (it->keyHash == h && it->key.size() == key.size() &&
            std::equal(it->key.begin(), it->key.end(), key.begin())) {
            m_entries.splice(m_entries.begin(), m_entries, it);
            return m_entries.front().value;
        }
    }
    return std::nullopt;
}

void SurfaceBakeCache::insert(std::vector<std::uint8_t> key, const BakedTextureSet& value) {
    if (key.empty() || key.size() > kMaxKeyBytes || !m_maxEntries || !m_capacityBytes) return;
    std::size_t bytes = 0u;
    for (const auto& payload : {value.baseColor, value.normal, value.metallicRoughnessAo}) {
        if (!payload) continue;
        const auto size = payload->bytes().size();
        if (size > m_capacityBytes || bytes > m_capacityBytes - size) return;
        bytes += size;
    }
    if (!bytes) return;
    const std::uint64_t h = fnv1a64(key);
    // Allocate the list node as well as its value before touching accepted
    // entries. A stack Entry alone cannot protect eviction from bad_alloc in
    // push_front. The private node can later publish by nonthrowing splice.
    // Duplicate payload references remain conservatively charged per role.
    std::list<Entry> candidate;
    candidate.push_front(Entry{std::move(key), value, bytes, h});
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        if (it->keyHash == h && it->key == candidate.front().key) {
            m_retainedBytes -= it->bytes;
            m_entries.erase(it);
            break;
        }
    }
    while (!m_entries.empty() && (m_entries.size() >= m_maxEntries ||
           m_retainedBytes > m_capacityBytes - bytes)) {
        m_retainedBytes -= m_entries.back().bytes;
        m_entries.pop_back();
    }
    m_entries.splice(m_entries.begin(), candidate);
    m_retainedBytes += bytes;
}

void SurfaceBakeCache::clear() noexcept {
    m_entries.clear();
    m_retainedBytes = 0u;
}

} // namespace mgfx::procedural2B::surfaces
