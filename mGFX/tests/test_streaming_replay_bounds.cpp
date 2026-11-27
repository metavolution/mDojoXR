#include "ReplayBounds.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>

namespace {
bool rejectAllocation = false;
}

void* operator new(std::size_t size) {
    if (rejectAllocation) throw std::bad_alloc();
    if (void* ptr = std::malloc(size ? size : 1)) return ptr;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

namespace {
using namespace streaming_showcase;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void run() {
    const ReplayBounds box{{-2, 1, 3}, {4, 5, 7}};
    rejectAllocation = true;
    const auto inside = squaredDistanceToReplayBounds(box, {0, 2, 4});
    const auto boundary = squaredDistanceToReplayBounds(box, {4, 5, 7});
    const auto face = squaredDistanceToReplayBounds(box, {7, 2, 5});
    const auto corner = squaredDistanceToReplayBounds(box, {-5, 9, 19});
    rejectAllocation = false;
    require(inside && *inside == 0, "inside has zero distance");
    require(boundary && *boundary == 0, "touching has zero distance");
    require(face && *face == 9, "face distance uses nearest point");
    require(corner && *corner == 169, "corner distance sums squared axes");
    const ReplayBounds point{{2, 2, 2}, {2, 2, 2}};
    const auto pointResult = squaredDistanceToReplayBounds(point, {2, 2, 3});
    require(pointResult && *pointResult == 1, "degenerate bounds are valid");
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double huge = std::numeric_limits<double>::max();
    const auto badOrder = squaredDistanceToReplayBounds({{1, 0, 0}, {0, 1, 1}}, {0, 0, 0});
    require(!badOrder && badOrder.error() == ReplayBoundsFailure::InvalidBounds, "reversed bounds rejected");
    for (double value : {inf, -inf, nan}) {
        const auto badBounds = squaredDistanceToReplayBounds({{0, value, 0}, {1, 1, 1}}, {0, 0, 0});
        require(!badBounds && badBounds.error() == ReplayBoundsFailure::InvalidBounds, "nonfinite bounds rejected");
        const auto badEye = squaredDistanceToReplayBounds(box, {0, value, 0});
        require(!badEye && badEye.error() == ReplayBoundsFailure::InvalidEye, "nonfinite eye rejected");
    }
    const auto overflow = squaredDistanceToReplayBounds(box, {huge, 0, 0});
    require(!overflow && overflow.error() == ReplayBoundsFailure::UnrepresentableDistance, "distance overflow rejected");
    const ReplayBounds far{{-huge, 0, 0}, {-huge, 0, 0}};
    const auto subtractionOverflow = squaredDistanceToReplayBounds(far, {huge, 0, 0});
    require(!subtractionOverflow && subtractionOverflow.error() == ReplayBoundsFailure::UnrepresentableDistance,
            "subtraction overflow rejected");
    const double large = std::sqrt(huge) / 2;
    const auto sumOverflow = squaredDistanceToReplayBounds({{0, 0, 0}, {0, 0, 0}}, {large * 1.5, large * 1.5, 0});
    require(!sumOverflow && sumOverflow.error() == ReplayBoundsFailure::UnrepresentableDistance,
            "sum overflow rejected");
}
}

int main() try {
    run();
    std::cout << "streaming replay bounds checks passed\n";
    return 0;
} catch (const std::exception& error) {
    rejectAllocation = false;
    std::cerr << "streaming replay bounds: " << error.what() << '\n';
    return 1;
}
