#include "mgfx/vk/FrameLoop.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <type_traits>

using namespace mgfx::vk;

// Assertions remain active in optimized builds.
#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << "check failed at " << __LINE__ << ": " #expr "\n"; std::abort(); \
} } while (false)

static_assert(std::is_same_v<decltype(&FrameLoop::requestCapture), void (FrameLoop::*)(CaptureFn)>);
static_assert(std::is_same_v<decltype(&FrameLoop::requestCaptureOutcome),
    CaptureAdmission (FrameLoop::*)(CaptureOutcomeFn)>);

int main() {
    const std::array<std::uint8_t, 4> pixel{1, 2, 3, 255};
    const CaptureResult metadata{1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr};

    // The receipt belongs to the submitted readback and is exposed only after
    // successful retirement with accessible pixels.
    {
        mgfx::EmissionFrameSample receipt;
        CHECK(receipt.add(20, 1.25, 1.1f, {true, .25f, .4f, .1f, true}));
        CHECK(receipt.add(10, 1.25, 1.f, {}, {true, .15f, -.075f}));
        const auto expected = receipt;
        CaptureLifecycle captures(1);
        int calls = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++calls;
            CHECK(out.status == CaptureStatus::Completed && out.submitted);
            CHECK(out.emission == expected && out.emission.hasPathTravel() && out.emission.hasOffsets());
        }) == CaptureAdmission::Accepted);
        CHECK(captures.beginRecording(0, metadata, {}, {}, receipt));
        receipt = {}; // Recording owns its own copy.
        captures.complete(0, pixel.data());
        CHECK(calls == 0);
        captures.markSubmitted(0);
        CHECK(captures.finishAfterRetirement([] { return VK_SUCCESS; },
              [&](std::size_t) { return pixel.data(); }) == VK_SUCCESS);
        CHECK(calls == 1);
    }
    {
        mgfx::EmissionFrameSample receipt;
        CHECK(receipt.add(10, 1.25, .8f, {}, {true, -.1f, .05f}));
        CaptureLifecycle captures(1);
        int calls = 0, reads = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++calls;
            CHECK(out.status == CaptureStatus::Failed && out.submitted);
            CHECK(out.emission.empty() && !out.emission.hasOffsets());
        }) == CaptureAdmission::Accepted);
        CHECK(captures.beginRecording(0, metadata, {}, {}, receipt));
        captures.markSubmitted(0);
        CHECK(captures.finishAfterRetirement([] { return VK_ERROR_DEVICE_LOST; },
              [&](std::size_t) { ++reads; return pixel.data(); }) == VK_ERROR_DEVICE_LOST);
        CHECK(calls == 1 && reads == 0);
    }
    for (auto status : {CaptureStatus::Failed, CaptureStatus::Cancelled}) {
        for (bool submitted : {false, true}) {
            mgfx::EmissionFrameSample receipt;
            CHECK(receipt.add(20, 1.25, 1.1f, {true, .25f, .4f, .1f, true}));
            CHECK(receipt.add(10, 1.25, .8f, {}, {true, -.1f, .05f}));
            CaptureLifecycle captures(1);
            int calls = 0;
            CHECK(captures.request([&](const CaptureOutcome& out) {
                ++calls;
                CHECK(out.status == status && out.submitted == submitted);
                CHECK(out.emission.empty() && !out.emission.hasPathTravel() && !out.emission.hasOffsets());
            }) == CaptureAdmission::Accepted);
            CHECK(captures.beginRecording(0, metadata, {}, {}, receipt));
            if (submitted) captures.markSubmitted(0);
            captures.stop(status);
            CHECK(calls == 1);
        }
    }
    {
        mgfx::EmissionFrameSample receipt;
        CHECK(receipt.add(20, 1.25, 1.1f, {true, .25f, .4f, .1f, true}));
        CHECK(receipt.add(10, 1.25, .8f, {}, {true, -.1f, .05f}));
        CaptureLifecycle captures(1);
        int calls = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++calls;
            CHECK(out.status == CaptureStatus::Failed && out.submitted);
            CHECK(out.emission.empty() && !out.emission.hasPathTravel() && !out.emission.hasOffsets());
        }) == CaptureAdmission::Accepted);
        CHECK(captures.beginRecording(0, metadata, {}, {}, receipt));
        captures.markSubmitted(0);
        captures.complete(0, nullptr);
        CHECK(calls == 1);
    }

    // Busy rejects B without replacing A. Recording alone cannot deliver pixels.
    {
        CaptureLifecycle captures(2);
        int calls = 0, rejectedCalls = 0;
        int currentGeneration = 42;
        CHECK(captures.request([&, generation = currentGeneration](const CaptureOutcome& out) {
            ++calls;
            CHECK(generation == 42 && currentGeneration == 99);
            CHECK(out.status == CaptureStatus::Completed && out.submitted);
            CHECK(out.image.width == 1 && out.image.height == 1);
            CHECK(out.image.format == VK_FORMAT_R8G8B8A8_UNORM);
            CHECK(out.image.pixels == pixel.data());
            CHECK(captures.request([](const auto&) {}) == CaptureAdmission::Busy);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.request([&](const auto&) { ++rejectedCalls; }) == CaptureAdmission::Busy);
        CHECK(captures.beginRecording(0, metadata));
        captures.complete(0, pixel.data());
        CHECK(calls == 0 && !captures.submitted(0));
        captures.markSubmitted(0);
        CHECK(captures.submitted(0) && calls == 0); // no completion evidence yet
        currentGeneration = 99;
        captures.complete(0, pixel.data());
        captures.complete(0, pixel.data());
        captures.stop();
        CHECK(calls == 1 && rejectedCalls == 0);
    }

    // Failure before recording, during recording, or at native submission.
    for (bool recorded : {false, true}) {
        CaptureLifecycle captures(1);
        int calls = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++calls;
            CHECK(out.status == CaptureStatus::Failed && !out.submitted);
            CHECK(!out.image.pixels);
        }) == CaptureAdmission::Accepted);
        if (recorded) CHECK(captures.beginRecording(0, metadata));
        captures.stop(CaptureStatus::Failed);
        captures.markSubmitted(0);
        captures.complete(0, pixel.data());
        captures.stop();
        CHECK(calls == 1);
        CHECK(captures.request([](const auto&) {}) == CaptureAdmission::Closed);
    }

    // Present/fence failure after submission reports submitted=true but never
    // reads pixels. Queued work and other in-flight slots settle independently.
    {
        CaptureLifecycle captures(2);
        int calls = 0;
        for (std::size_t slot = 0; slot < 2; ++slot) {
            CHECK(captures.request([&](const CaptureOutcome& out) {
                ++calls;
                CHECK(out.status == CaptureStatus::Failed && out.submitted);
                CHECK(!out.image.pixels);
                throw std::runtime_error("injected callback exception");
            }) == CaptureAdmission::Accepted);
            CHECK(captures.beginRecording(slot, metadata));
            captures.markSubmitted(slot);
        }
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++calls;
            CHECK(out.status == CaptureStatus::Failed && !out.submitted);
            CHECK(captures.request([](const auto&) {}) == CaptureAdmission::Closed);
        }) == CaptureAdmission::Accepted);
        captures.stop(CaptureStatus::Failed);
        captures.stop();
        captures.complete(0, pixel.data());
        CHECK(calls == 3);
    }

    // Metadata is copied before resize/control changes. A throwing success
    // callback cannot prevent another slot's completion or be delivered twice.
    {
        CaptureLifecycle captures(2);
        int calls = 0;
        for (std::size_t slot = 0; slot < 2; ++slot) {
            auto info = metadata;
            info.width = static_cast<std::uint32_t>(slot + 1);
            CHECK(captures.request([&, slot](const CaptureOutcome& out) {
                ++calls;
                CHECK(out.status == CaptureStatus::Completed);
                CHECK(out.image.width == slot + 1);
                CHECK(out.image.format == metadata.format);
                if (slot == 0) throw std::runtime_error("injected success callback exception");
            }) == CaptureAdmission::Accepted);
            CHECK(captures.beginRecording(slot, info));
            info.width = 99; info.format = VK_FORMAT_UNDEFINED;
            captures.markSubmitted(slot);
        }
        captures.complete(0, pixel.data());
        captures.complete(1, pixel.data());
        captures.stop();
        CHECK(calls == 2);
    }

    // Explicit cancellation settles callbacks but carries no completion proof.
    for (bool submitted : {false, true}) {
        CaptureLifecycle captures(1);
        int calls = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++calls;
            CHECK(out.status == CaptureStatus::Cancelled && out.submitted == submitted);
            CHECK(!out.image.pixels);
        }) == CaptureAdmission::Accepted);
        if (submitted) {
            CHECK(captures.beginRecording(0, metadata));
            captures.markSubmitted(0);
        }
        captures.stop(); captures.stop();
        CHECK(calls == 1);
    }

    // No success if the completed buffer could not be mapped.
    {
        CaptureLifecycle captures(1);
        int calls = 0;
        CHECK(captures.request({}) == CaptureAdmission::Invalid);
        CHECK(captures.request([&](const CaptureOutcome& out) {
            ++calls;
            CHECK(out.status == CaptureStatus::Failed && out.submitted && !out.image.pixels);
        }) == CaptureAdmission::Accepted);
        CHECK(captures.beginRecording(0, metadata));
        captures.markSubmitted(0);
        captures.complete(0, nullptr);
        CHECK(calls == 1);
    }
    std::cout << "capture lifecycle checks passed\n";
}
