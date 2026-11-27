#pragma once

#include <cstdint>

namespace mgfx {

// CPU recording observations for one MeshPass lifetime. Includes its shadow
// and eye passes; excludes text/sky/post. Neither submission nor GPU execution
// is implied, and indirect packet counts are not visible instance counts.
struct DrawCommandCounts {
    bool known = false;
    std::uint64_t directCalls = 0;
    std::uint64_t indirectCalls = 0;
    std::uint64_t indirectPackets = 0;
};

} // namespace mgfx
