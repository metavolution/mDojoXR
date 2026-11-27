#include <cstdio>
#include <type_traits>

#include "mgfx/vk/FrameSubmissionBudget.h"
#include "mgfx/vk/FrameLoop.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

void noOpCommit(void*, std::uint64_t, bool) noexcept {}

}  // namespace

int main() {
    static_assert(std::is_trivially_copyable_v<mgfx::vk::FrameLoop::SubmitCommit>);
    const mgfx::vk::FrameLoop::SubmitCommit empty{};
    const mgfx::vk::FrameLoop::SubmitCommit active{
        .handler = &noOpCommit,
        .context = nullptr,
        .payload = 7,
    };
    if (empty || !active) {
        return fail("submit commits must be explicit fixed records");
    }

    constexpr mgfx::vk::FrameSubmissionBudget defaults{};
    if (!defaults.acceptsExternal(0) || !defaults.acceptsExternal(7) ||
        defaults.acceptsExternal(8)) {
        return fail("external semaphore budget is not a strict bounded admission gate");
    }
    if (!defaults.acceptsCommit(0) || !defaults.acceptsCommit(3) ||
        defaults.acceptsCommit(4)) {
        return fail("submit callback budget is not a strict bounded admission gate");
    }

    constexpr mgfx::vk::FrameSubmissionBudget noCapacity{
        .maxExternalSemaphores = 0,
        .maxCommitCallbacks = 0,
    };
    if (noCapacity.acceptsExternal(0) || noCapacity.acceptsCommit(0)) {
        return fail("zero budget must fail closed");
    }

    std::printf("frame submission budget contract ok\n");
    return 0;
}
