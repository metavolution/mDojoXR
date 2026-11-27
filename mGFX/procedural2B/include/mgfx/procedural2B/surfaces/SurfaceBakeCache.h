#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"

namespace mgfx::procedural2B::surfaces {

// Canonical process-local key construction. Each producer must encode every
// effective input and increment its algorithm version when evaluation changes.
// This is not a persisted content identity or an external cache manifest.
class SurfaceBakeKeyBuilder {
public:
    void u32(std::uint32_t value);
    void u64(std::uint64_t value);
    void boolean(bool value);
    void scalar(float value);
    void text(std::string_view value);
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> finish() &&;

private:
    std::vector<std::uint8_t> m_bytes;
    bool m_valid = true;
};

// Host-owned, single-threaded LRU. Only immutable prepared payloads are shared;
// this never bypasses candidate or native admission and performs no disk I/O.
// The byte cap and retainedBytes() charge immutable mip payload bytes. Key and
// entry metadata are separately bounded by the entry and key limits.
// The owner must account for cached payloads *and* any published/candidate
// scenes retaining payloads, including those evicted from this cache. Summing
// all three byte totals conservatively may double-count shared payloads.
class SurfaceBakeCache {
public:
    explicit SurfaceBakeCache(std::size_t capacityBytes, std::size_t maxEntries = 32u);
    [[nodiscard]] std::optional<BakedTextureSet> find(std::span<const std::uint8_t> key);
    // Oversized entries and invalid/empty keys are not cached.
    // Allocation failure preserves existing values, LRU order and accounting.
    void insert(std::vector<std::uint8_t> key, const BakedTextureSet& value);
    void clear() noexcept;
    [[nodiscard]] std::size_t retainedBytes() const noexcept { return m_retainedBytes; }
    [[nodiscard]] std::size_t capacityBytes() const noexcept { return m_capacityBytes; }
    [[nodiscard]] std::size_t entryCount() const noexcept { return m_entries.size(); }

private:
    struct Entry {
        std::vector<std::uint8_t> key;
        BakedTextureSet value;
        std::size_t bytes = 0u;
        std::uint64_t keyHash = 0u;
    };
    std::size_t m_capacityBytes = 0u;
    std::size_t m_maxEntries = 0u;
    std::size_t m_retainedBytes = 0u;
    std::list<Entry> m_entries;
};

} // namespace mgfx::procedural2B::surfaces
