// Real observer/evidence protocol; no renderer, device, window or simulation.
#include "DesktopRunObservation.h"

#include <cstdio>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace epi_sculpt;
using Evidence = DesktopPrimaryCadenceEvidence;

void check(bool okay, const char* message) {
    if (!okay) throw std::runtime_error(message);
}

void transportReportChecks() {
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::path("desktop-transport-test-" +
        std::to_string(suffix) + ".jsonl");
    struct RemoveReport {
        std::filesystem::path path;
        ~RemoveReport() { std::error_code ignored; std::filesystem::remove(path, ignored); }
    } cleanup{path};

    DesktopRunOptions options{};
    options.report = path;
    {
        DesktopRunObservation observer(options);
        observer.start();
        mgfx::RenderFrameGpuTelemetry completed{};
        observer.frame(mgfx::vk::FrameOutcome::SubmittedPresented, 1.0, 1, 101,
                       "mixed", std::nullopt, std::nullopt, completed);
        completed.sampled = true;
        completed.submissionSerial = 101;
        observer.frame(mgfx::vk::FrameOutcome::SubmittedPresented, 1.0, 1, 102,
                       "external", std::nullopt, true, completed);
        completed.submissionSerial = 102;
        observer.frame(mgfx::vk::FrameOutcome::SubmittedPresented, 1.0, 1, 103,
                       "staged", std::nullopt, false, completed);
        completed.submissionSerial = 103;
        observer.observeGpu(1, completed);
        check(observer.finish(), "transport fixture failed to finish");
    }
    std::ifstream report(path);
    check(bool(report), "transport report not readable");
    std::array<bool, 3> frames{}, gpu{};
    const std::array<std::string_view, 3> expected{
        "\"transport\":null", "\"transport\":\"external-memory\"",
        "\"transport\":\"host-staged\""};
    std::string line;
    while (std::getline(report, line)) {
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const std::string serial = "\"submission\":" + std::to_string(101 + i);
            if (line.find(serial) == std::string::npos) continue;
            const bool isFrame = line.find("\"kind\":\"frame\"") != std::string::npos;
            const bool isGpu = line.find("\"kind\":\"gpu\"") != std::string::npos;
            if (!isFrame && !isGpu) continue;
            check(line.find(expected[i]) != std::string::npos, "incorrect transport for submitted frame");
            check(line.find("\"host_primary_accepted_ordinal\":null") != std::string::npos,
                  "unknown ordinal did not remain null");
            auto& found = isFrame ? frames[i] : gpu[i];
            check(!found, "duplicate transport record");
            found = true;
        }
    }
    for (std::size_t i = 0; i < expected.size(); ++i)
        check(frames[i] && gpu[i], "missing frame or lagged GPU transport record");
}

void unitChecks() {
    Evidence evidence;
    check(!evidence.complete() && evidence.result() == Evidence::Result::Pending, "premature completion");
    evidence.event("companion-progress", "observed");
    check(evidence.result() == Evidence::Result::Pending, "companion acquired primary authority");
    evidence.event("pause", "applied");
    evidence.event("paused-primary-ordinal", "observed");
    check(!evidence.complete(), "pause alone completed scenario");
    evidence.event("resume", "applied");
    evidence.event("resumed-primary-progress", "observed");
    check(evidence.complete(), "ordered observed receipts did not complete");
    evidence.event("resumed-primary-progress", "observed");
    check(evidence.result() == Evidence::Result::Failed, "duplicate receipt was accepted");

    Evidence missing;
    missing.event("paused-primary-ordinal", "observed");
    check(missing.result() == Evidence::Result::Failed, "receipt without command accepted");
    Evidence unavailable;
    unavailable.event("pause", "applied");
    unavailable.event("paused-primary-ordinal", "unavailable");
    unavailable.event("resume", "applied");
    unavailable.event("resumed-primary-progress", "observed");
    check(!unavailable.complete() && unavailable.result() == Evidence::Result::Unavailable,
          "unavailable evidence became success");

    DesktopScenarioCaptureEvidence capture;
    DesktopCaptureReceipt receipt{true, true, true, 1, 101};
    check(!capture.complete(), "missing capture completed");
    capture.request("requested", 100);
    check(capture.status() == "pending", "request alone completed capture");
    capture.receive(&receipt);
    receipt.persisted = false;
    check(capture.complete(), "capture evidence was not copied");
    capture.receive(&receipt);
    check(capture.status() == "failed", "duplicate capture result accepted");
    DesktopScenarioCaptureEvidence early;
    early.receive(nullptr);
    early.request("requested", 100);
    check(early.status() == "failed", "out-of-order capture failure was repaired");
    DesktopScenarioCaptureEvidence repeated;
    repeated.request("requested", 100);
    repeated.request("requested", 100);
    receipt.persisted = true;
    repeated.receive(&receipt);
    check(!repeated.complete(), "duplicate capture request was repaired");
}

// Batch bridge for the independently implemented Python report contract. Each
// line is one receipt trace; a fresh ledger prevents evidence leaking across runs.
void checkTraces() {
    std::string line;
    while (std::getline(std::cin, line)) {
        Evidence evidence;
        std::istringstream trace(line);
        std::string token;
        while (trace >> token) {
            const auto separator = token.find('/');
            check(separator != std::string::npos, "malformed test trace");
            const std::string_view event(token);
            evidence.event(event.substr(0, separator), event.substr(separator + 1));
        }
        std::cout << Evidence::name(evidence.result()) << '\n';
    }
}

bool run(const std::filesystem::path& report, std::string_view mode) {
    DesktopRunOptions options{};
    options.frames = 180;
    options.basicScenario = mode != "not-basic";
    options.report = report;
    DesktopRunObservation observer(options);
    std::uint64_t ordinal = 0, pausedOrdinal = 0, resumedOrdinal = 0;
    bool paused = false, resumed = false;
    DesktopCaptureReceipt capture;
    observer.start();
    if (mode == "out-of-order") observer.event("resumed-primary-progress", "observed");
    for (unsigned frame = 0; frame < 180; ++frame) {
        if (const auto action = observer.nextAction()) {
            switch (*action) {
            case DesktopScenarioAction::Pause:
                paused = true;
                observer.event("pause", "applied");
                break;
            case DesktopScenarioAction::Orbit:
                pausedOrdinal = ordinal;
                observer.event("orbit-while-paused", "applied");
                break;
            case DesktopScenarioAction::Resume:
                observer.event("paused-primary-ordinal", mode == "pause-unavailable" ? "unavailable"
                    : mode == "unsupported" ? "unsupported-by-test"
                    : pausedOrdinal == ordinal ? "observed" : "failed");
                if (mode == "duplicate") observer.event("paused-primary-ordinal", "observed");
                resumedOrdinal = ordinal;
                paused = false;
                resumed = true;
                observer.event("resume", "applied");
                break;
            case DesktopScenarioAction::Palette:
                if (mode != "missing") observer.event("resumed-primary-progress",
                    mode == "resume-unavailable" ? "unavailable"
                    : ordinal > resumedOrdinal ? "observed" : "failed");
                observer.event("palette", "unsupported-by-test");
                break;
            case DesktopScenarioAction::Capture:
                observer.event("capture", "requested");
                capture.admitted = true;
                capture.deviceGeneration = 1;
                break;
            case DesktopScenarioAction::Resize: observer.event("resize", "requested"); break;
            case DesktopScenarioAction::Restore: observer.event("restore", "requested"); break;
            case DesktopScenarioAction::Views: observer.event("views", "unsupported-by-test"); break;
            }
        }
        if ((!paused && !(resumed && mode == "resume-failed")) || (paused && mode == "pause-failed")) ++ordinal;
        observer.frame(mgfx::vk::FrameOutcome::SubmittedPresented, 1.0, 1, frame + 1,
                       "device-free-fixture", ordinal, false, {});
    }
    if (options.basicScenario && mode != "capture-missing") {
        capture.finished = true;
        capture.persisted = mode != "capture-failed";
        capture.submission = 101; // A generated fixture frame after request attempt 100.
        observer.scenarioCaptureResult(mode == "capture-null" ? nullptr : &capture);
        if (mode == "capture-duplicate") observer.scenarioCaptureResult(&capture);
    }
    return observer.finish();
}
} // namespace

int main(int argc, char** argv) try {
    unitChecks();
    if (argc == 2 && std::string_view(argv[1]) == "--cadence-traces") {
        checkTraces();
        return 0;
    }
    if (argc == 3) {
        const std::string_view mode(argv[2]);
        const bool expected = mode == "observed" || mode == "not-basic";
        check(run(argv[1], mode) == expected, "real observer returned wrong completion result");
    } else if (argc == 1) {
        transportReportChecks();
        for (const auto* mode : {"observed", "pause-unavailable", "resume-unavailable", "pause-failed",
                                 "resume-failed", "missing", "duplicate", "out-of-order", "unsupported", "not-basic",
                                 "capture-missing", "capture-failed", "capture-null", "capture-duplicate"}) {
            const std::string_view value(mode);
            check(run({}, value) == (value == "observed" || value == "not-basic"), "observer completion mismatch");
        }
    } else return 2;
    std::puts("Desktop observation: primary cadence and capture receipt contracts passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Desktop primary cadence failed: %s\n", error.what());
    return 1;
}
