#pragma once

// Stable process policy for originating-session recording. Kept separate from
// AppOptions so session planning, startup admission, summaries, and provenance
// can name recording semantics without importing the whole CLI vocabulary.

namespace mdojo {

enum class RecordingPolicy {
    Disabled,
    BestEffort,
    Required,
};

[[nodiscard]] inline constexpr bool recordingEnabled(RecordingPolicy policy) noexcept {
    return policy != RecordingPolicy::Disabled;
}

[[nodiscard]] inline constexpr bool recordingRequired(RecordingPolicy policy) noexcept {
    return policy == RecordingPolicy::Required;
}

[[nodiscard]] inline constexpr const char* recordingPolicyName(
    RecordingPolicy policy) noexcept {
    switch (policy) {
        case RecordingPolicy::Disabled: return "disabled";
        case RecordingPolicy::BestEffort: return "best-effort";
        case RecordingPolicy::Required: return "required";
    }
    return "unknown";
}

}  // namespace mdojo
