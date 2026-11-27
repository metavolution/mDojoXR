#pragma once

#include <array>
#include <cstdint>

namespace mgfx {

// SHA-256 of the exact input bytes supplied to successful shader-module
// creation. No paths, handles, source recipe or driver-generated code. A zero
// byte count means unobserved; the digest alone is not an authenticity claim.
struct ShaderModuleContentIdentity {
    std::uint64_t byteCount = 0;
    std::array<std::uint8_t, 32> sha256{};

    [[nodiscard]] constexpr bool valid() const noexcept {
        return byteCount != 0 && byteCount % 4U == 0;
    }
};

struct GraphicsShaderContentIdentity {
    ShaderModuleContentIdentity vertex{};
    ShaderModuleContentIdentity fragment{};

    [[nodiscard]] constexpr bool valid() const noexcept {
        return vertex.valid() && fragment.valid();
    }
};

} // namespace mgfx
