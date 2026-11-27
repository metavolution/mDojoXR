#pragma once
#include <cmath>

namespace mdojo {
// Synthetic source input only. Live tracking never consumes diagnostic poses.
struct MockQuestViewPose {
    float pitchRadians = 0;
    float headHeightM = 1.7f;
    float x = 0, z = 0;
    bool operator==(const MockQuestViewPose&) const = default;
    bool valid() const noexcept {
        return std::isfinite(pitchRadians) && std::abs(pitchRadians) < 1.5707964f &&
            std::isfinite(headHeightM) && headHeightM >= .1f && headHeightM <= 3 &&
            std::isfinite(x) && std::abs(x) <= 24 && std::isfinite(z) && std::abs(z) <= 32;
    }
};
}
