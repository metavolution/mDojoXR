#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mdojo {
// Immutable CPU generation and pre-cull native adoption facts.
struct Room03x2Facts {
    std::string uri, recipeSha256, modulesSha256, budgetSha256, layoutSha256;
    std::string outputSha256, animationSha256;
    std::vector<std::string> textureSha256;
    std::uint64_t uniqueTriangles=0, expandedTriangles=0, instances=0, textureBytes=0;
    std::uint64_t transientBytes=0, work=0;
    std::uint32_t materials=0, staticBatches=0, replayItems=0, replayItemLimit=0;
};
} // namespace mdojo
