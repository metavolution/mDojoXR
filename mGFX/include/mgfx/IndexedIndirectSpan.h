#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace mgfx {

// Value-only command interval, not buffer ownership or proof of buffer bounds.
// One indexed command contains five 32-bit words. Native consumers assert the ABI.
struct IndexedIndirectSpan {
    static constexpr std::uint32_t kCommandBytes = 5U * sizeof(std::uint32_t);

    std::uint64_t offset = 0;
    std::uint32_t drawCount = 0;
    std::uint32_t stride = 0; // Zero selects tightly packed commands.

    [[nodiscard]] constexpr std::uint32_t effectiveStride() const noexcept {
        return stride == 0U ? kCommandBytes : stride;
    }

    // Cursor for a following command, including any stride padding. Promote
    // before multiplication: count*stride may exceed 4 GiB for a valid span.
    [[nodiscard]] constexpr std::optional<std::uint64_t> nextCommandOffset() const noexcept {
        const auto step = effectiveStride();
        if (drawCount == 0U || (offset & 3U) != 0U || step < kCommandBytes || (step & 3U) != 0U)
            return std::nullopt;
        const auto bytes = std::uint64_t{drawCount} * step;
        if (offset > std::numeric_limits<std::uint64_t>::max() - bytes)
            return std::nullopt;
        return offset + bytes;
    }

    // Refusal leaves both inputs untouched; callers may emit separate runs.
    // maxDrawCount is an explicit batching budget, not an inferred device limit.
    [[nodiscard]] constexpr std::optional<IndexedIndirectSpan> appended(
        const IndexedIndirectSpan& next,
        std::uint32_t maxDrawCount = std::numeric_limits<std::uint32_t>::max()) const noexcept {
        const auto end = nextCommandOffset();
        if (!end || !next.nextCommandOffset() || *end != next.offset ||
            effectiveStride() != next.effectiveStride() || drawCount > maxDrawCount ||
            next.drawCount > maxDrawCount - drawCount)
            return std::nullopt;
        return IndexedIndirectSpan{offset, drawCount + next.drawCount, effectiveStride()};
    }
};

} // namespace mgfx
