#pragma once

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace mgfx::vk {

// Strict authoring gate for a deliberately narrow fragment-shader edit. The
// accepted module is already native-loaded. Candidate structure, declarations,
// interfaces, execution modes, result/type IDs and control flow must remain
// byte-for-byte identical. Only finite float32 constant values and operands of
// selected floating-point arithmetic may change. This is stronger than an ABI
// reflection match, but deliberately rejects most valid shader edits.
// It proves neither visual quality nor semantic safety of authored values.
[[nodiscard]] inline bool compatibleFragmentLiteralEdit(
        std::span<const std::uint32_t> accepted,
        std::span<const std::uint32_t> candidate) {
    constexpr std::uint32_t kMagic = 0x07230203U;
    constexpr std::size_t kMaxConstants = 65536U;
    if (accepted.size() != candidate.size() || accepted.size() < 5 ||
        accepted[0] != kMagic || candidate[0] != kMagic) return false;
    for (std::size_t i = 0; i < 5; ++i)
        if (accepted[i] != candidate[i]) return false;

    // Float type IDs and constant result IDs are bounded by the real module,
    // not its untrusted header's advertised ID bound.
    std::unordered_set<std::uint32_t> floatTypes;
    std::unordered_map<std::uint32_t, std::uint32_t> constants;
    for (std::size_t i = 5; i < accepted.size();) {
        const std::size_t count = accepted[i] >> 16U;
        const auto op = accepted[i] & 0xffffU;
        if (!count || count > accepted.size() - i || accepted[i] != candidate[i]) return false;
        if (op == 22U && count == 3U && accepted[i + 2] == 32U)
            floatTypes.insert(accepted[i + 1]); // OpTypeFloat
        if (op == 43U && count == 4U && floatTypes.contains(accepted[i + 1])) {
            if (constants.size() >= kMaxConstants) return false;
            constants.emplace(accepted[i + 2], accepted[i + 1]); // OpConstant
        }
        i += count;
    }

    bool inFunction = false;
    for (std::size_t i = 5; i < accepted.size();) {
        const std::size_t count = accepted[i] >> 16U;
        const auto op = accepted[i] & 0xffffU;
        if (op == 54U) inFunction = true; // OpFunction
        for (std::size_t j = 1; j < count; ++j) {
            if (accepted[i + j] == candidate[i + j]) continue;
            if (op == 43U && count == 4U && j == 3U &&
                floatTypes.contains(accepted[i + 1]) &&
                std::isfinite(std::bit_cast<float>(candidate[i + j]))) continue;
            // OpExtInst operands begin after its set and instruction number;
            // arithmetic operands begin after result type and result ID.
            const bool operand = inFunction &&
                ((op == 12U && j >= 5U) ||
                 ((op == 127U || op == 129U || op == 131U || op == 133U ||
                   op == 136U || op == 142U) && j >= 3U));
            if (!operand) return false;
            const auto oldConstant = constants.find(accepted[i + j]);
            const auto newConstant = constants.find(candidate[i + j]);
            if (oldConstant == constants.end() || newConstant == constants.end() ||
                oldConstant->second != newConstant->second) return false;
        }
        if (op == 56U) inFunction = false; // OpFunctionEnd
        i += count;
    }
    return true;
}

} // namespace mgfx::vk
