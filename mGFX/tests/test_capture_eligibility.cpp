#include "mgfx/vk/CaptureLifecycle.h"
#include <array>
#include <cstdlib>
#include <iostream>

using namespace mgfx::vk;
#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << "check failed at " << __LINE__ << ": " #expr "\n"; std::abort(); \
} } while (false)

int main() {
    constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    constexpr auto format = VK_FORMAT_R8G8B8A8_UNORM;
    const std::array<std::uint8_t, 4> pixel{1, 2, 3, 255};
    for (auto supported : {format, VK_FORMAT_R8G8B8A8_SRGB,
                          VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB}) {
        const auto e = captureEligibility({1920, 1080}, supported, usage, false);
        CHECK(e.issue == CaptureReadbackIssue::None && e.bytes == 1920ULL * 1080 * 4);
    }

    struct Rejection { VkImageUsageFlags usage; VkFormat format; bool xr;
                       VkExtent2D extent; CaptureReadbackIssue issue; };
    for (const auto& r : {
        Rejection{VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, format, false, {1, 1}, CaptureReadbackIssue::MissingTransferSource},
        Rejection{usage, VK_FORMAT_R16G16B16A16_SFLOAT, false, {1, 1}, CaptureReadbackIssue::UnsupportedFormat},
        Rejection{usage, VK_FORMAT_R8G8B8_UNORM, false, {1, 1}, CaptureReadbackIssue::UnsupportedFormat},
        Rejection{usage, VK_FORMAT_UNDEFINED, false, {1, 1}, CaptureReadbackIssue::UnsupportedFormat},
        Rejection{usage, format, true, {1, 1}, CaptureReadbackIssue::UnsupportedXr},
        Rejection{usage, format, false, {UINT32_MAX, UINT32_MAX}, CaptureReadbackIssue::SizeOverflow}}) {
        CaptureLifecycle captures(1);
        int outcomes = 0, allocations = 0, copies = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++outcomes;
            CHECK(out.status == CaptureStatus::Failed && !out.submitted);
            CHECK(out.readbackIssue == r.issue && out.image.pixels == nullptr);
        }) == CaptureAdmission::Accepted);
        // Same production gate as FrameLoop: no allocation/copy on zero bytes.
        const auto bytes = captures.prepareReadback(0,
            {r.extent.width, r.extent.height, r.format, nullptr}, r.usage, r.xr);
        if (bytes) { ++allocations; ++copies; }
        CHECK(bytes == 0 && outcomes == 1 && allocations == 0 && copies == 0);
        CHECK(!captures.queued() && !captures.submitted(0));
        CHECK(captures.prepareReadback(0, {1, 1, format, nullptr}, usage, false) == 0);
        captures.stop();
        CHECK(outcomes == 1);
    }

    // Minimized extent defers rather than rejecting or dropping the callback.
    {
        CaptureLifecycle captures(1);
        int outcomes = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++outcomes; CHECK(out.status == CaptureStatus::Completed);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(0, {0, 10, format, nullptr}, usage, false) == 0);
        CHECK(captures.prepareReadback(0, {10, 0, format, nullptr}, usage, false) == 0);
        CHECK(captures.queued() && outcomes == 0);
        CHECK(captures.prepareReadback(0, {1, 1, format, nullptr}, usage, false) == 4);
        captures.markSubmitted(0);
        captures.complete(0, pixel.data());
        CHECK(outcomes == 1);
    }

    // Capability change on recreation affects new requests only; rejection
    // leaves an older submitted slot and future admission intact.
    {
        CaptureLifecycle captures(2);
        int oldCompleted = 0, rejected = 0, newCompleted = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++oldCompleted;
            CHECK(out.status == CaptureStatus::Completed && out.submitted);
            CHECK(out.image.width == 1 && out.image.height == 1 && out.image.format == format);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(0, {1, 1, format, nullptr}, usage, false) == 4);
        captures.markSubmitted(0);
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++rejected;
            CHECK(out.readbackIssue == CaptureReadbackIssue::MissingTransferSource);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(1, {80, 60, VK_FORMAT_B8G8R8A8_SRGB, nullptr}, 0, false) == 0);
        CHECK(captures.submitted(0) && oldCompleted == 0 && rejected == 1);
        captures.complete(0, pixel.data());
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++newCompleted; CHECK(out.status == CaptureStatus::Completed);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(1, {1, 1, VK_FORMAT_B8G8R8A8_SRGB, nullptr}, usage, false) == 4);
        captures.markSubmitted(1); captures.complete(1, pixel.data());
        captures.stop();
        CHECK(oldCompleted == 1 && rejected == 1 && newCompleted == 1);
    }
    // An allocation refusal settles only this recorded request. The older
    // submitted slot can still complete and later admission remains open.
    {
        CHECK(captureAllocationFailureRecoverable(VK_ERROR_OUT_OF_HOST_MEMORY));
        CHECK(captureAllocationFailureRecoverable(VK_ERROR_OUT_OF_DEVICE_MEMORY));
        CHECK(!captureAllocationFailureRecoverable(VK_ERROR_DEVICE_LOST));
        CHECK(!captureAllocationFailureRecoverable(VK_ERROR_SURFACE_LOST_KHR));
        CHECK(!captureAllocationFailureRecoverable(VK_ERROR_UNKNOWN));
        CaptureLifecycle captures(2);
        int oldCompleted = 0, refused = 0, nextCompleted = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++oldCompleted; CHECK(out.status == CaptureStatus::Completed && out.submitted && out.submissionSerial == 9);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(0, {1, 1, format, nullptr}, usage, false) == 4);
        captures.markSubmitted(0, 9);
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++refused; CHECK(out.status == CaptureStatus::Failed && !out.submitted &&
                out.submissionSerial == 0 && out.image.pixels == nullptr &&
                out.readbackIssue == CaptureReadbackIssue::AllocationFailed);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(1, {100, 100, format, nullptr}, usage, false) == 40000);
        CHECK(captures.failRecordedAllocation(1));
        CHECK(!captures.failRecordedAllocation(1) && refused == 1 && captures.submitted(0));
        CHECK(!captures.failRecordedAllocation(0) && oldCompleted == 0);
        captures.complete(0, pixel.data());
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++nextCompleted; CHECK(out.status == CaptureStatus::Completed && out.submissionSerial == 10);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(1, {1, 1, format, nullptr}, usage, false) == 4);
        captures.markSubmitted(1, 10); captures.complete(1, pixel.data());
        captures.stop();
        CHECK(oldCompleted == 1 && refused == 1 && nextCompleted == 1);
    }
    // Device loss closes callback admission without claiming completion or
    // native retirement. Recorded, submitted and queued requests settle once.
    {
        CaptureLifecycle captures(2);
        int submitted = 0, recorded = 0, queued = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++submitted;
            CHECK(out.status == CaptureStatus::Failed && out.submitted &&
                out.submissionSerial == 41 && out.image.pixels == nullptr);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(0, {1, 1, format, nullptr}, usage, false) == 4);
        captures.markSubmitted(0, 41);
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++recorded;
            CHECK(out.status == CaptureStatus::Failed && !out.submitted &&
                out.submissionSerial == 0 && out.image.pixels == nullptr);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(1, {1, 1, format, nullptr}, usage, false) == 4);
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++queued;
            CHECK(out.status == CaptureStatus::Failed && !out.submitted &&
                out.submissionSerial == 0 && out.image.pixels == nullptr);
        }) == CaptureAdmission::Accepted);
        captures.stop(CaptureStatus::Failed);
        CHECK(captures.request([](const CaptureOutcome&) {}) == CaptureAdmission::Closed);
        captures.complete(0, pixel.data());
        captures.stop(CaptureStatus::Failed);
        CHECK(submitted == 1 && recorded == 1 && queued == 1);
    }
    std::cout << "capture eligibility checks passed\n";
}
