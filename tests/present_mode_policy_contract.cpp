#include <array>
#include <cstdio>

#include "mgfx/vk/PresentModePolicy.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

}  // namespace

int main() {
    using mgfx::vk::selectPresentMode;
    constexpr std::array modes{
        VK_PRESENT_MODE_FIFO_KHR,
        VK_PRESENT_MODE_MAILBOX_KHR,
        VK_PRESENT_MODE_IMMEDIATE_KHR,
    };
    if (selectPresentMode(modes, true, false) != VK_PRESENT_MODE_MAILBOX_KHR) {
        return fail("interactive desktop preference did not select mailbox");
    }
    if (selectPresentMode(modes, true, true) != VK_PRESENT_MODE_IMMEDIATE_KHR) {
        return fail("explicit uncapped request did not outrank mailbox");
    }
    constexpr std::array noImmediate{
        VK_PRESENT_MODE_FIFO_KHR,
        VK_PRESENT_MODE_MAILBOX_KHR,
    };
    if (selectPresentMode(noImmediate, true, true) != VK_PRESENT_MODE_MAILBOX_KHR) {
        return fail("uncapped fallback did not retain mailbox when immediate is unavailable");
    }
    constexpr std::array fifoOnly{VK_PRESENT_MODE_FIFO_KHR};
    if (selectPresentMode(fifoOnly, true, true) != VK_PRESENT_MODE_FIFO_KHR) {
        return fail("FIFO fallback was not preserved");
    }
    if (mgfx::vk::presentModeName(VK_PRESENT_MODE_IMMEDIATE_KHR) != "immediate") {
        return fail("present mode receipt label drifted");
    }
    std::printf("present mode policy contract ok\n");
    return 0;
}
