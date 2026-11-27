#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace mgfx {

[[nodiscard]] constexpr std::uint32_t indirectDrawBatchLimit(
    bool multiDrawEnabled, std::uint32_t reportedMaximum) noexcept {
    // Zero is unavailable, rather than an invented device capability.
    return reportedMaximum == 0U ? 0U : multiDrawEnabled ? reportedMaximum : 1U;
}

// Prevalidated native call partition. It owns only values, never GPU backing.
// Logical coalescing and native device limits remain separate decisions.
class IndirectDrawBatches {
public:
    struct Batch {
        std::uint64_t offset;
        std::uint32_t drawCount;
        std::uint32_t stride;
    };

    [[nodiscard]] static constexpr std::optional<IndirectDrawBatches> make(
        std::uint64_t offset, std::uint32_t count, std::uint32_t stride,
        std::uint32_t commandBytes, std::uint32_t batchLimit) noexcept {
        if (count == 0U) return IndirectDrawBatches{0, 0, 0, 0};
        // A single command does not consume stride; canonicalize it explicitly.
        const auto step = count == 1U || stride == 0U ? commandBytes : stride;
        if (batchLimit == 0U || commandBytes == 0U || (commandBytes & 3U) != 0U ||
            (offset & 3U) != 0U || step < commandBytes || (step & 3U) != 0U)
            return std::nullopt;
        // Validate all reads before the first call. Padding after the last
        // command is not read, so it must not enlarge the required interval.
        const auto bytes = std::uint64_t{count - 1U} * step + commandBytes;
        if (offset > std::numeric_limits<std::uint64_t>::max() - bytes)
            return std::nullopt;
        return IndirectDrawBatches{offset, count, step, batchLimit};
    }

    // ceil(remaining / limit), without overflow or walking the commands.
    // The empty value deliberately has limit zero; do not divide in that case.
    [[nodiscard]] constexpr std::uint32_t remainingBatchCount() const noexcept {
        return remaining_ == 0U ? 0U : 1U + (remaining_ - 1U) / limit_;
    }

    [[nodiscard]] constexpr std::optional<Batch> next() noexcept {
        if (remaining_ == 0U) return std::nullopt;
        const auto count = remaining_ < limit_ ? remaining_ : limit_;
        const Batch result{offset_, count, stride_};
        remaining_ -= count;
        if (remaining_ != 0U) offset_ += std::uint64_t{count} * stride_;
        return result;
    }

private:
    constexpr IndirectDrawBatches(std::uint64_t offset, std::uint32_t remaining,
                                 std::uint32_t stride, std::uint32_t limit) noexcept
        : offset_(offset), remaining_(remaining), stride_(stride), limit_(limit) {}
    std::uint64_t offset_;
    std::uint32_t remaining_, stride_, limit_;
};

} // namespace mgfx
