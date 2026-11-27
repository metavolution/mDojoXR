#pragma once
// Declared engine baseline: mGFX-v0.2.0-alpha01 (2026-11-10).

#include <cstdint>

namespace mgfx::version {

inline constexpr std::uint32_t major = 0;
inline constexpr std::uint32_t minor = 2;
inline constexpr std::uint32_t patch = 0;
inline constexpr char string[] = "0.2.0-alpha01";
inline constexpr char label[] = "mGFX-v0.2.0-alpha01";

// Native engine-version fields carry the numeric base; engine names retain alpha01.
inline constexpr std::uint32_t packed = (major << 22U) | (minor << 12U) | patch;

} // namespace mgfx::version
