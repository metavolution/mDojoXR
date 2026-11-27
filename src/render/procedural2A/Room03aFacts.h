#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mdojo {
// Value-only publication evidence. Available in module-off builds as well;
// native adoption is reported only after both scene handles pass admission.
struct Room03aFacts {
    std::string uri, recipeSha256, modulesSha256, budgetSha256, layoutSha256;
    std::string outputSha256, animationSha256;
    std::vector<std::string> textureSha256;
    std::uint64_t uniqueTriangles=0, expandedTriangles=0, instances=0, textureBytes=0;
    std::uint64_t transientBytes=0, work=0, nodes=0, edges=0;
    std::uint32_t materials=0, dynamicInstances=0, requestedFeatures=0, admittedFeatures=0;
    bool saturated=false;
    // Native pre-cull replay items, not observed GPU draws or frame timings.
    std::uint32_t staticBatches=0, dynamicBatches=0, replayItems=0, replayItemLimit=0;
};
} // namespace mdojo
