#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Independently examine the texels and weights of a normalized linear sample.
// The raster viewport is [origin, origin+floor(extent/2)) in each axis.
void verifyAxis(int extent, int tileAxis, double localUV, double tapDelta) {
    const int tileExtent = extent / 2;
    const int first = tileAxis * tileExtent;
    const int last = first + tileExtent - 1;
    const double low = (first + 0.5) / extent;
    const double high = (last + 0.5) / extent;
    const double base = std::clamp((first + localUV * tileExtent) / extent, low, high);
    const double sample = std::clamp(base + tapDelta / extent, low, high);
    const double coordinate = sample * extent - 0.5;
    const int lower = static_cast<int>(std::floor(coordinate));
    const double fraction = coordinate - lower;
    constexpr double epsilon = 1e-10;
    if (1.0 - fraction > epsilon)
        require(lower >= first && lower <= last, "linear lower texel crossed tile");
    if (fraction > epsilon)
        require(lower + 1 >= first && lower + 1 <= last, "linear upper texel crossed tile");
}
} // namespace

int main() try {
    // Old edge clamp samples the pixels on both sides of an internal seam.
    const double oldSeam = 0.5 * 2048.0 - 0.5;
    require(std::floor(oldSeam) == 1023 && oldSeam - std::floor(oldSeam) == 0.5,
            "test needs a witness for the original cross-tile interpolation");
    constexpr std::array<int, 9> extents{2,3,4,5,7,8,13,2048,2049};
    constexpr std::array<double, 7> local{0.0, 1e-6, 0.25, 0.5, 0.75, 1.0-1e-6, 1.0};
    constexpr std::array<double, 7> taps{-28.0, -2.0, -0.25, 0.0, 0.25, 2.0, 28.0};
    for (const int width : extents) for (const int height : extents)
        for (int tile = 0; tile < 4; ++tile)
            for (const double u : local) for (const double v : local)
                for (const double dx : taps) for (const double dy : taps) {
                    verifyAxis(width, tile & 1, u, dx);
                    verifyAxis(height, tile >> 1, v, dy);
                }
    std::cout << "shadow atlas bilinear footprints stay within each raster tile\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "shadow atlas footprint failed: " << e.what() << '\n';
    return 1;
}
