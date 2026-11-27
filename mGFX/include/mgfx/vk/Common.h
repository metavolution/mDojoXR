// mgfx/vk/Common.h — shared utilities for the Vulkan backend.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Every backend file pulls this in for: the Vulkan headers, the VK_CHECK
// helper that throws on non-success, and a tiny set of inline utilities
// that don't deserve their own header.
//
// The macro VK_CHECK is *the* error-handling convention in the backend.
// Vulkan returns VkResult codes; a code is "success-ish" if it equals
// VK_SUCCESS or VK_INCOMPLETE / VK_SUBOPTIMAL_KHR (which are still
// recoverable). Anything else throws — backend init is a fail-fast path,
// not a recovery path. Steady-state per-frame code uses local error
// handling (e.g., recreate-on-OUT_OF_DATE in FrameLoop).
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vulkan/vulkan.h>

namespace mgfx::vk {

// Stable render-graph resource identity. Human-readable names are retained for
// diagnostics and registration, while the per-frame hot path passes ResourceID
// values directly between orchestration stages. This keeps synchronization
// dependencies explicit without repeated string hashing.
using ResourceID = std::size_t;
inline constexpr ResourceID kInvalidResourceID =
    std::numeric_limits<ResourceID>::max();

[[nodiscard]] constexpr bool isValidResourceID(ResourceID id) noexcept {
    return id != kInvalidResourceID;
}

// Preserve the native result across subsystem boundaries. It remains a
// std::runtime_error for compatibility with existing fail-fast callers, while
// recovery-aware owners can classify surface and device loss without parsing
// diagnostic text.
class VulkanError : public std::runtime_error {
public:
    VulkanError(std::string message, VkResult result)
        : std::runtime_error(std::move(message)), m_result(result) {}

    [[nodiscard]] VkResult result() const noexcept { return m_result; }

private:
    VkResult m_result = VK_ERROR_UNKNOWN;
};

// Translate a VkResult into a human-readable name for diagnostics.
// We only cover the codes you actually see during normal use; rare ones
// fall through to the numeric value.
const char* resultString(VkResult r) noexcept;

[[noreturn]] void throwVk(const char* call, VkResult r, const char* file, int line);

#define VK_CHECK(expr)                                                        \
    do {                                                                       \
        ::VkResult _vk_r = (expr);                                             \
        if (_vk_r != VK_SUCCESS) {                                             \
            ::mgfx::vk::throwVk(#expr, _vk_r, __FILE__, __LINE__);             \
        }                                                                      \
    } while (0)

}  // namespace mgfx::vk
