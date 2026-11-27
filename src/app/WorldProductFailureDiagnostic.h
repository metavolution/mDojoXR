#pragma once

#include "app/SessionRunResult.h"
#include <array>
#include <cstdio>

namespace mdojo {
// Failure-only projection for the existing copied operational detail. Content
// codes never enter native result fields; this text grants no recovery policy.
// The phase name and uint8 code fit well inside the fixed destination.
[[nodiscard]] inline std::array<char, 128> worldProductFailureDiagnostic(
    ) noexcept {
    std::array<char, 128> detail{};
    std::snprintf(detail.data(), detail.size(), "world-code=%u; world-operation=%s",
        static_cast<unsigned>(failure.code));
    return detail;
}

// One cold projection for both active hosts. Copy the exception's text and
// world facts before their owners expire; native result fields remain empty.
// SessionRunResult retains terminal flags and first-cause ownership.
[[nodiscard]] inline std::array<char, 128> recordWorldProductFailure(
    SessionRunResult& result, const char* message) noexcept {
    const auto detail = worldProductFailureDiagnostic(failure);
    result.failHost(OperationalFailureStage::SessionExecution, message, detail.data());
    return detail;
}
} // namespace mdojo
