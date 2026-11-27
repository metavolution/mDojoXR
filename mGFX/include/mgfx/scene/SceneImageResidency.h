#pragma once

// Construction-time accounting for one private native scene generation.
// Counts each retained Image object once, not CPU payloads or process/device RSS.
// Owner-thread only; callers bound scene inventories and own native lifetimes.
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <unordered_set>

#include "mgfx/scene/SceneHandle.h"
#include "mgfx/vk/Image.h"

namespace mgfx::scene {

class SceneImageResidency {
public:
    explicit SceneImageResidency(std::size_t byteLimit) : m_byteLimit(byteLimit) {}
    SceneImageResidency(const SceneImageResidency&) = delete;
    SceneImageResidency& operator=(const SceneImageResidency&) = delete;

    [[nodiscard]] std::size_t byteLimit() const noexcept { return m_byteLimit; }

    // Borrows identities only. Callers must retain all previously admitted
    // images while making further calls, preventing address reuse from hiding
    // new allocations. On failure, discard the private candidate and tracker:
    // earlier images from this handle may already have contributed to the total.
    // Destruction never dereferences identities or retains native resources.
    [[nodiscard]] std::size_t admit(const SceneHandle& handle) {
        if (!handle.textures) return m_bytes;
        for (const auto& image : *handle.textures) {
            if (!image || m_images.contains(image.get())) continue;
            const auto nativeBytes = image->allocationSize();
            if (nativeBytes > std::numeric_limits<std::size_t>::max())
                throw std::overflow_error("Scene image allocation exceeds host accounting range");
            const auto bytes = static_cast<std::size_t>(nativeBytes);
            if (bytes > std::numeric_limits<std::size_t>::max() - m_bytes)
                throw std::overflow_error("Scene image residency byte count overflow");
            const auto nextBytes = m_bytes + bytes;
            if (nextBytes > m_byteLimit)
                throw std::runtime_error("Scene image residency allowance exceeded");

            // Allocate the identity entry before committing its scalar charge.
            // If insertion fails, this image is not marked or charged.
            m_images.insert(image.get());
            m_bytes = nextBytes;
        }
        return m_bytes;
    }

private:
    const std::size_t m_byteLimit;
    std::size_t m_bytes = 0;
    std::unordered_set<const vk::Image*> m_images;
};

} // namespace mgfx::scene
