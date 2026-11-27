#include "../src/FrameGraphCapacity.h"

#include <limits>
#include <stdexcept>

int main() {
    constexpr auto base = mgfx::rendererFrameGraphCapacity();
    constexpr auto empty = mgfx::rendererFrameGraphCapacity({});
    static_assert(empty.resources == base.resources && empty.passes == base.passes &&
                  empty.readsPerPass == base.readsPerPass &&
                  empty.writesPerPass == base.writesPerPass &&
                  empty.imageExitsPerPass == base.imageExitsPerPass &&
                  empty.nameBytes == base.nameBytes &&
                  empty.callbackBytesPerPass == base.callbackBytesPerPass);
    constexpr auto extended = mgfx::rendererFrameGraphCapacity({
        .extraResources = 12, .extraPasses = 7, .readsPerPass = 15,
        .writesPerPass = 2, .imageExitsPerPass = 5, .nameBytes = 96,
        .callbackBytesPerPass = 256});
    static_assert(extended.resources == base.resources + 12 &&
                  extended.passes == base.passes + 7 &&
                  extended.readsPerPass == 15 &&
                  extended.writesPerPass == base.writesPerPass &&
                  extended.imageExitsPerPass == 5 && extended.nameBytes == 96 &&
                  extended.callbackBytesPerPass == 256);
    bool resourceOverflow = false;
    try {
        (void)mgfx::rendererFrameGraphCapacity({
            .extraResources = std::numeric_limits<std::size_t>::max()});
    } catch (const std::overflow_error&) {
        resourceOverflow = true;
    }
    bool passOverflow = false;
    try {
        (void)mgfx::rendererFrameGraphCapacity({
            .extraPasses = std::numeric_limits<std::size_t>::max()});
    } catch (const std::overflow_error&) {
        passOverflow = true;
    }
    return resourceOverflow && passOverflow ? 0 : 1;
}
