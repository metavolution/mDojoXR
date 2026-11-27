#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

namespace mgfx::vk {

// Keep the native OpenXR result separate from Vulkan and policy results.
// Like XRFrameReceipt, the copied code uses signed 32-bit storage so hosts can
// retain diagnostic evidence without requiring the optional OpenXR SDK here.
class XRError : public std::runtime_error {
public:
    XRError(std::string message, std::int32_t result)
        : std::runtime_error(std::move(message)), m_result(result) {}

    [[nodiscard]] std::int32_t result() const noexcept { return m_result; }

private:
    std::int32_t m_result;
};

}  // namespace mgfx::vk
