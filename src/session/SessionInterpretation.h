#pragma once

// Distinguishes the semantic claim made by one execution of SessionRuntime.
// An originating evaluation produces the sidecars/progression associated with
// the captured run. A reinterpretation replays historical canonical evidence
// through the *current* algorithms and must never masquerade as the historical
// gameplay result.

#include <cstdint>

namespace mdojo {

enum class SessionInterpretationKind : uint8_t {
    OriginatingEvaluation = 0,
    CurrentRuntimeReinterpretation = 1,
};

[[nodiscard]] constexpr const char* sessionInterpretationKindName(
    SessionInterpretationKind kind) noexcept {
    switch (kind) {
        case SessionInterpretationKind::OriginatingEvaluation:
            return "originating-evaluation";
        case SessionInterpretationKind::CurrentRuntimeReinterpretation:
            return "current-runtime-reinterpretation";
    }
    return "unknown";
}

[[nodiscard]] constexpr bool isOriginatingEvaluation(
    SessionInterpretationKind kind) noexcept {
    return kind == SessionInterpretationKind::OriginatingEvaluation;
}

}  // namespace mdojo
