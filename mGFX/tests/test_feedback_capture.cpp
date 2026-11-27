#include "FeedbackCapture.h"
#include "epi/mode/feedback_session.hpp"
#include "epi/inspection/feedback_capture.hpp"

#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

using namespace epi;
using namespace epi::feedback_demo;
using namespace mgfx::vk;
namespace fs = std::filesystem;

// Always active, including optimized test builds.
#define CHECK(x) do { if (!(x)) { std::cerr << "failed " << __LINE__ << ": " #x "\n"; std::abort(); } } while (false)

static std::string readText(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    CHECK(file);
    return {std::istreambuf_iterator<char>(file), {}};
}

static std::vector<fs::path> bundles(const fs::path& directory) {
    std::vector<fs::path> result;
    if (fs::exists(directory)) {
        for (const auto& entry : fs::directory_iterator(directory)) {
            CHECK(entry.is_directory() && entry.path().extension() != ".pending");
            result.push_back(entry.path());
        }
    }
    return result;
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    // The caller supplies a dedicated scratch directory, never a capture library.
    const fs::path root = argv[1];
    CHECK(!fs::exists(root));
    mode::FeedbackSession session(VisualMode{});
    auto intent = session.prepare(0.01f);
    CHECK(intent && session.accept(*intent));
    FeedbackFieldDescriptor field{};
    field.generation = intent->generation();
    field.resetEpoch = intent->reset_epoch();
    field.width = 2;
    field.height = 1;
    field.sourceStateId = "capture-test-field";
    const auto presentation = presentation::feedback_presentation_intent_from_mode(intent->resolved_mode());
    const FeedbackCaptureFrame frame{{2, 1}, 2, 3};
    const CaptureResult image{2, 1, VK_FORMAT_R8G8B8A8_UNORM};
    const std::array<std::uint8_t, 8> pixels{1, 2, 3, 255, 4, 5, 6, 255};
    const auto arm = [&](FeedbackCapture& capture, CaptureLifecycle& lifecycle) {
        return capture.arm(frame, field, FeedbackFieldTransport::HostStaged, *intent,
                           presentation, [&](CaptureOutcomeFn callback) {
                               return lifecycle.request(std::move(callback));
                           });
    };
    const auto inspect = [&](const fs::path& directory, std::uint64_t serial, bool confirmed,
                             const char* outcome) {
        const auto paths = bundles(directory);
        CHECK(paths.size() == 1);
        const auto metadata = readText(paths.front() / "observation.txt");
        const auto inspected = inspection::inspect_feedback_capture(paths.front());
        CHECK(inspected.observation.submissionJoined && inspected.observation.submissionSerial == serial);
        CHECK(inspected.observation.presentationConfirmed == confirmed);
        for (const auto& line : {
                 std::string("schema=epic-feedback-capture-v5\n"),
                 std::string("device_generation=2\nsurface_generation=3\n"),
                 "submission_serial=" + std::to_string(serial) + "\n",
                 "readback_submission_serial=" + std::to_string(serial) + "\n",
                 "generation=" + std::to_string(field.generation) + "\n",
                 "reset_epoch=" + std::to_string(field.resetEpoch) + "\n",
                 "native_outcome=" + std::string(outcome) + "\n",
                 "presentation_confirmed=" + std::to_string(confirmed) + "\n"})
            CHECK(metadata.find(line) != metadata.npos);
        CHECK(metadata.find("recursive_field_checkpoint=false\n") != metadata.npos);
        CHECK(readText(paths.front() / "state.epimode").find("display_width = 2") != std::string::npos);
        CHECK(!readText(paths.front() / "intent.epimode").empty());
        const auto png = readText(paths.front() / "frame.png");
        CHECK(png.size() > 8 && png.substr(0, 8) == std::string("\x89PNG\r\n\x1a\n", 8));
    };

    // Recreation may retire readback before drawFrameOutcome returns. There
    // must be no filesystem effects until its originating outcome settles.
    {
        const auto directory = root / "early-readback";
        FeedbackCapture capture(directory, true);
        CaptureLifecycle lifecycle(1);
        capture.request();
        CHECK(arm(capture, lifecycle));
        CHECK(lifecycle.beginRecording(0, image));
        lifecycle.markSubmitted(0, 42);
        lifecycle.complete(0, pixels.data());
        capture.flush();
        CHECK(!fs::exists(directory));
        capture.settle(FrameOutcome::SubmittedPresented, 42, 2, 3);
        capture.settle(FrameOutcome::SubmittedPresented, 99, 9, 9); // Cannot rebind.
        capture.flush();
        capture.flush(true);
        CHECK(!capture.hadFailure());
        inspect(directory, 42, true, "submitted-presented");
    }
    for (auto outcome : {FrameOutcome::SubmittedSwapchainRecreated,
                         FrameOutcome::SubmittedSwapchainRecreationDeferred}) {
        const auto directory = root / (outcome == FrameOutcome::SubmittedSwapchainRecreated
            ? "recreated" : "deferred");
        FeedbackCapture capture(directory, false);
        CaptureLifecycle lifecycle(1);
        capture.request();
        CHECK(arm(capture, lifecycle));
        CHECK(lifecycle.beginRecording(0, image));
        lifecycle.markSubmitted(0, 43);
        capture.settle(outcome, 43, 2, 3);
        capture.flush();
        CHECK(!fs::exists(directory));
        lifecycle.complete(0, pixels.data());
        capture.flush();
        CHECK(!capture.hadFailure());
        inspect(directory, 43, false, outcome == FrameOutcome::SubmittedSwapchainRecreated
            ? "submitted-swapchain-recreated" : "submitted-recreation-deferred");
    }

    // Every invalid join must fail before the writer creates even a parent
    // directory. A skipped outcome cannot borrow a stale last-submitted counter.
    for (unsigned failure = 0; failure < 10; ++failure) {
        const auto directory = root / ("reject-" + std::to_string(failure));
        FeedbackCapture capture(directory, true);
        CaptureLifecycle lifecycle(1);
        capture.request();
        CHECK(arm(capture, lifecycle));
        CHECK(lifecycle.beginRecording(0, image));
        lifecycle.markSubmitted(0, failure == 2 ? 0 : failure == 0 ? 43 : 42);
        if (failure != 6) {
            capture.settle(failure == 3 ? FrameOutcome::SkippedImageUnavailable
                : failure == 9 ? FrameOutcome::DeviceReconstructionRequired
                : FrameOutcome::SubmittedPresented,
                failure == 1 ? 0 : 42, failure == 4 ? 4 : 2, failure == 5 ? 4 : 3);
        }
        if (failure == 7) lifecycle.stop(CaptureStatus::Cancelled);
        else lifecycle.complete(0, failure == 8 ? nullptr : pixels.data());
        capture.flush();
        if (failure == 6) CHECK(!capture.hadFailure()); // Still awaiting settlement.
        capture.flush(true); // Unknown outcome on unwind must fail closed.
        CHECK(capture.hadFailure() && !fs::exists(directory));
    }
    {
        FeedbackCapture capture(root / "unsubmitted", true);
        CaptureOutcomeFn callback;
        capture.request();
        CHECK(capture.arm(frame, field, FeedbackFieldTransport::HostStaged, *intent,
            presentation, [&](CaptureOutcomeFn fn) {
                callback = std::move(fn);
                return CaptureAdmission::Accepted;
            }));
        capture.settle(FrameOutcome::SubmittedPresented, 42, 2, 3);
        auto readbackImage = image;
        readbackImage.pixels = pixels.data();
        callback({CaptureStatus::Completed, false, readbackImage, CaptureReadbackIssue::None, 42});
        capture.flush();
        CHECK(capture.hadFailure() && !fs::exists(root / "unsubmitted"));
    }
    // Busy admission preserves intent. Failure elsewhere cannot relabel the
    // frozen mathematical generation or consume simulation time.
    {
        const auto directory = root / "busy";
        FeedbackCapture capture(directory, true);
        CaptureLifecycle busy(1), fresh(1);
        CHECK(busy.request([](const auto&) {}) == CaptureAdmission::Accepted);
        capture.request();
        CHECK(!arm(capture, busy) && !capture.hadFailure());
        CHECK(arm(capture, fresh)); // No second request needed.
        CHECK(fresh.beginRecording(0, image));
        fresh.markSubmitted(0, 42);
        capture.settle(FrameOutcome::SubmittedPresented, 42, 2, 3);
        // A newer session generation cannot alter the pending capture values.
        auto newer = session.prepare(0.01f);
        CHECK(newer && session.accept(*newer));
        fresh.complete(0, pixels.data());
        capture.flush();
        inspect(directory, 42, true, "submitted-presented");
    }
    for (auto admission : {CaptureAdmission::Closed, CaptureAdmission::Invalid}) {
        FeedbackCapture capture(root / "closed", true);
        capture.request();
        CHECK(!capture.arm(frame, field, FeedbackFieldTransport::HostStaged, *intent,
                           presentation, [admission](auto) { return admission; }));
        CHECK(capture.hadFailure() && !fs::exists(root / "closed"));
    }
    for (auto missing : {FeedbackCaptureFrame{{2, 1}, 0, 3}, FeedbackCaptureFrame{{2, 1}, 2, 0}}) {
        FeedbackCapture capture(root / "missing-namespace", true);
        capture.request();
        CHECK(!capture.arm(missing, field, FeedbackFieldTransport::HostStaged, *intent,
                           presentation, [](auto) { CHECK(false); return CaptureAdmission::Accepted; }));
        CHECK(capture.hadFailure() && !fs::exists(root / "missing-namespace"));
    }
    CHECK(session.generation() == field.generation + 1);
    fs::remove_all(root);
    std::cout << "Feedback capture submission/namespace and bundle checks passed\n";
}
