#pragma once

#include <cstdint>

namespace mgfx {
// Value identity only. MaterialLibrary owns allocation and lifetime; carrying a
// handle does not require its native resources or Vulkan headers.
using MaterialHandle = std::uint32_t;
constexpr MaterialHandle kInvalidMaterial = ~0u;
} // namespace mgfx
