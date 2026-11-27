#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mgfx {

// Cold snapshot of the named owner's committed native pipeline requirements.
// A report covers only its documented owners, not future lazy construction or
// complete application delivery. Query at an externally synchronized boundary.
struct CommittedShaderArtifacts {
    // Native pipeline slots, including slots that share shader modules.
    std::uint32_t pipelineCount = 0;
    // Sorted unique logical shaders/...spv paths from successful construction.
    // These are requirements, not loaded-byte identity or freshness evidence.
    std::vector<std::string> paths;
};

} // namespace mgfx
