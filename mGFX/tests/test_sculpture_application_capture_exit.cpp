#include "SculptureCaptureExit.h"
#include "mgfx/vk/CaptureLifecycle.h"
#include <array>
#include <cstdlib>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) std::abort(); } while (0)
using namespace mgfx::vk;
using epi_sculpt::SculptureCaptureExit;
struct Loop {
    CaptureLifecycle captures{2};
    int finishes = 0, cancels = 0, waits = 0, reads = 0;
    VkResult retirement = VK_SUCCESS;
    bool active = false, retired = false;
    std::array<std::uint8_t, 4> pixels{255, 0, 0, 255};
    VkResult wait() { ++waits; retired = retirement == VK_SUCCESS; return retirement; }
    VkResult finishCaptures() {
        ++finishes;
        if (active) return VK_NOT_READY;
        return captures.finishAfterRetirement([&] { return wait(); }, [&](std::size_t) {
            CHECK(retired); ++reads; return pixels.data();
        });
    }
    void cancelCaptures() { ++cancels; captures.stop(); }
    void record(bool submit) {
        CHECK(captures.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr}));
        if (submit) captures.markSubmitted(0);
    }
};
int main() {
    for (bool normal : {false, true}) for (bool submitted : {false, true}) {
        Loop loop; SculptureCaptureExit exit;
        int saved = 0, cancelled = 0, state = 7;
        bool ownersAlive = true;
        CHECK(loop.captures.request([&, snapshot = state](const CaptureOutcome& out) {
            CHECK(ownersAlive);
            if (normal && submitted) {
                CHECK(loop.retired && out.status == CaptureStatus::Completed);
                CHECK(snapshot == 7 && out.image.pixels[0] == 255); ++saved;
            } else { CHECK(out.status == CaptureStatus::Cancelled); ++cancelled; }
        }) == CaptureAdmission::Accepted);
        loop.record(submitted); state = 99;
        CHECK(exit.finish(normal, loop, [&] { return loop.wait(); }) == VK_SUCCESS);
        ownersAlive = false;
        CHECK(exit.finish(false, loop, [&] { return loop.wait(); }) == VK_SUCCESS);
        CHECK(loop.waits == 1 && saved == int(normal && submitted));
        CHECK(cancelled == int(!(normal && submitted)));
        CHECK(loop.reads == saved);
        CHECK(loop.captures.request([](const auto&) {}) == CaptureAdmission::Closed);
    }
    // Queued requests and empty close need no extra frame or submission.
    for (bool queued : {false, true}) {
        Loop loop; SculptureCaptureExit exit; int cancelled = 0;
        if (queued) CHECK(loop.captures.request([&](const auto& out) {
            CHECK(out.status == CaptureStatus::Cancelled); ++cancelled;
        }) == CaptureAdmission::Accepted);
        CHECK(exit.finish(true, loop, [&] { return loop.wait(); }) == VK_SUCCESS);
        CHECK(loop.reads == 0 && cancelled == int(queued));
    }
    for (bool active : {false, true}) {
        Loop loop; SculptureCaptureExit exit;
        loop.active = active; loop.retirement = VK_ERROR_DEVICE_LOST;
        CHECK(loop.captures.request([](const auto& out) {
            CHECK(out.status != CaptureStatus::Completed);
        }) == CaptureAdmission::Accepted);
        loop.record(true);
        const auto result = exit.finish(true, loop, [&] { return loop.wait(); });
        CHECK(result == (active ? VK_NOT_READY : VK_ERROR_DEVICE_LOST));
        CHECK(exit.finish(false, loop, [&] { return loop.wait(); }) == result);
        CHECK(loop.finishes == 1 && loop.reads == 0);
        // Test the same fail-stop boundary used by Application, without a core dump.
        auto pid = fork(); CHECK(pid >= 0);
        if (pid == 0) {
            std::set_terminate([] { _exit(77); });
            SculptureCaptureExit::requireRetired(result); _exit(0);
        }
        int status = 0; CHECK(waitpid(pid, &status, 0) == pid);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 77);
    }
    // Exception-unwind path never invokes the normal-close operation.
    Loop loop; SculptureCaptureExit exit;
    CHECK(exit.finish(false, loop, []() -> VkResult { throw std::runtime_error("wait"); }) == VK_ERROR_UNKNOWN);
    CHECK(loop.cancels == 1 && loop.finishes == 0);
    std::puts("Application capture exit checks passed");
}
