#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace mgfx::procedural2B::patterns {

// Pattern-local ceilings, subordinate to the caller's whole-composition budget.
// Work units count declared algorithm operations, not elapsed time or CPU cycles.
struct PatternGenerationLimits {
    std::size_t maxPathSamples = 4096u;
    std::uint64_t maxWorkUnits = 8'000'000ull;
    std::uint64_t maxWorkingBytes = 4ull * 1024ull * 1024ull;
};

struct PatternGenerationStats {
    std::size_t pathSamples = 0;
    std::uint64_t workUnits = 0;
    // Conservative live payload envelope; excludes allocator/task/driver overhead.
    std::uint64_t workingBytes = 0;
};

enum class PatternGenerationFailure : std::uint8_t {
    InvalidInput, OutputLimit, WorkLimit, ScratchLimit
};
struct PatternGenerationError {
    PatternGenerationFailure reason = PatternGenerationFailure::InvalidInput;
    std::string message;
};

} // namespace mgfx::procedural2B::patterns
