#pragma once

#include <cstddef>

namespace mgfx {

// Additional declarations owned by a host's bounded graph producers. Resource
// names remain registered across graph resets, so extraResources covers all
// names over the producer's lifetime, not just one frame. Passes are per frame.
// The other fields are maximum sizes for any one declaration or callback.
struct FrameGraphContributionBudget {
    std::size_t extraResources = 0;
    std::size_t extraPasses = 0;
    std::size_t readsPerPass = 0;
    std::size_t writesPerPass = 0;
    std::size_t imageExitsPerPass = 0;
    std::size_t nameBytes = 0;
    std::size_t callbackBytesPerPass = 0;
};

} // namespace mgfx
