#pragma once

#include "mgfx/math/Types.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace mgfx::scene {

// These are CPU admission helpers, not a pose owner. Double intermediates keep
// small/large authored scales from overflowing float determinant arithmetic.
inline bool skinningMatrixRepresentable(const glm::dmat4& matrix) noexcept {
    constexpr double limit = std::numeric_limits<float>::max();
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            const double value = matrix[column][row];
            if (!std::isfinite(value) || std::abs(value) > limit) return false;
        }
    }
    return true;
}

// Only skinned mesh transforms need this inverse. A zero scale on unrelated
// static content is not rejected by this contract. There is no arbitrary
// determinant epsilon: small valid scales remain eligible when representable.
// This is finite/range admission, not a condition-number or precision guarantee.
inline bool tryInvertSkinningTransform(const math::mat4& world,
                                      glm::dmat4& inverse) noexcept {
    const glm::dmat4 source(world);
    if (!skinningMatrixRepresentable(source)) return false;
    const double determinant = glm::determinant(source);
    if (!std::isfinite(determinant) || determinant == 0.0) return false;
    const glm::dmat4 candidate = glm::inverse(source);
    if (!skinningMatrixRepresentable(candidate)) return false;
    inverse = candidate;
    return true;
}

// Multiply in double, then admit the final float upload representation.
// Output changes only after the complete candidate has passed admission.
inline bool tryComposeSkinningMatrix(const glm::dmat4& inverseWorld,
                                    const math::mat4& jointGlobal,
                                    const math::mat4& inverseBind,
                                    math::mat4& output) noexcept {
    const glm::dmat4 global(jointGlobal), bind(inverseBind);
    if (!skinningMatrixRepresentable(inverseWorld) ||
        !skinningMatrixRepresentable(global) ||
        !skinningMatrixRepresentable(bind)) return false;
    const glm::dmat4 candidate = inverseWorld * global * bind;
    if (!skinningMatrixRepresentable(candidate)) return false;
    output = math::mat4(candidate);
    return true;
}

// Caller-owned candidate/claim buffers have the same fixed palette extent.
// Sharing is permitted only for the same finite float value, not a tolerance
// match between different poses. Rejection never overwrites an earlier claim.
inline bool tryAdmitSkinningMatrixWrite(std::span<math::mat4> matrices,
                                       std::span<std::uint8_t> claimed,
                                       std::size_t offset,
                                       const math::mat4& candidate) noexcept {
    if (matrices.size() != claimed.size() || offset >= matrices.size()) return false;
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(candidate[column][row])) return false;
            if (claimed[offset] && matrices[offset][column][row] != candidate[column][row])
                return false;
        }
    }
    if (!claimed[offset]) {
        matrices[offset] = candidate;
        claimed[offset] = 1;
    }
    return true;
}

} // namespace mgfx::scene
