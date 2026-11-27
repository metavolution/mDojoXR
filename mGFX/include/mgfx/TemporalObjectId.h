#pragma once

#include <compare>
#include <cstdint>

namespace mgfx {

// Stable renderer-local identity for one rigid draw object.  Zero is the
// explicit "no predecessor contract" sentinel.  IDs are observation identity,
// not scientific identity: they tell the renderer which accepted transform a
// motion vector may compare against and nothing about producer state.
struct TemporalObjectId final {
    std::uint64_t value = 0U;
    // Wind pilot requires a nonzero revision of immutable topology, material,
    // LOD and vertex/instance overrides (including any packed wind speed cap).
    // Change it whenever those inputs change. Wind/gust feature transitions are
    // detected separately; frame wind/phase/strength have accepted eye history.
    // Existing rigid-only callers may leave this zero.
    std::uint64_t revision = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept { return value != 0U; }
    friend constexpr bool operator==(TemporalObjectId, TemporalObjectId) noexcept = default;
    friend constexpr auto operator<=>(TemporalObjectId, TemporalObjectId) noexcept = default;
};

} // namespace mgfx
