#pragma once

#include <array>
#include <cmath>

namespace mgfx::proc2a {
inline constexpr unsigned starStreamLayerCount=3;
inline constexpr unsigned starStreamCopyCount=5;
inline constexpr unsigned starStreamStarsPerLayer=128;
inline constexpr float starStreamSegmentLength=80.f;
inline constexpr std::array<float,starStreamLayerCount> starStreamSpeeds{8.f,12.f,16.f};
inline constexpr std::array<float,starStreamCopyCount> starStreamCopyCenters{-160.f,-80.f,0.f,80.f,160.f};

// Compute phase without multiplying an unbounded timestamp. Negative or non-finite timestamps and invalid layer indices have phase zero.
inline float starStreamOffset(double seconds,unsigned layer) noexcept {
    if(layer>=starStreamLayerCount || !std::isfinite(seconds) || seconds<0) return 0.f;
    const double period=double(starStreamSegmentLength)/starStreamSpeeds[layer];
    double phase=std::fmod(seconds,period);
    const float offset=static_cast<float>(phase*starStreamSpeeds[layer]);
    return offset>=starStreamSegmentLength ? 0.f : offset;
}
} // namespace mgfx::proc2a
