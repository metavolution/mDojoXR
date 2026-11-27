#include <cstdint>
#include <iostream>

#include "mgfx/FrameSlotPolicy.h"

int main() {
    using mgfx::resolveFrameSlotCount;
    if (resolveFrameSlotCount(2, 2) != 2 ||
        resolveFrameSlotCount(2, 3) != 3 ||
        resolveFrameSlotCount(3, 1) != 1 ||
        resolveFrameSlotCount(0, 0) != 1 ||
        resolveFrameSlotCount(4, 0) != 4) {
        std::cerr << "frame-slot policy contract failed\n";
        return 1;
    }
    return 0;
}
