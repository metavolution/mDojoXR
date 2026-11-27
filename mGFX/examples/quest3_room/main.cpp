#include "RoomScene.h"
#include "RoomProfile.h"
#include "RoomMeasurements.h"
#include "mgfx/Engine.h"
#include "mgfx/vk/FrameOutcome.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <fcntl.h>
#include <unistd.h>

namespace {
struct Options {
    bool questHigh = false;
    bool hidden = false;
    bool screenEnabled = true;
    quest3_room::RoomVisibility visibility = quest3_room::RoomVisibility::Reference;
    bool visibilitySpecified = false;
    double seconds = 0.0;
    double captureAt = 0.0;
    bool captureAtSpecified = false;
    double warmup = 1.0;
    bool warmupSpecified = false;
    bool measure = false;
    std::optional<std::pair<int, int>> size;
    std::filesystem::path capture;
    std::filesystem::path receipt;
};

bool safeRelativePath(const std::filesystem::path& path) {
    if (path.empty() || path.is_absolute() || path.has_root_path()) return false;
    for (const auto& component : path)
        if (component == ".." || component == "." || component.empty()) return false;
    return path.has_filename();
}

Options parseOptions(int argc, char** argv) {
    Options result;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (argument == "--hidden") { result.hidden = true; continue; }
        if (argument == "--screen-off") { result.screenEnabled = false; continue; }
        if (argument == "--visibility" && i + 1 < argc) {
            if (result.visibilitySpecified) throw std::invalid_argument("only one visibility policy is allowed");
            result.visibilitySpecified = true;
            const std::string_view value(argv[++i]);
            if (value == "reference") result.visibility = quest3_room::RoomVisibility::Reference;
            else if (value == "adaptive") result.visibility = quest3_room::RoomVisibility::Adaptive;
            else if (value == "off") result.visibility = quest3_room::RoomVisibility::Off;
            else throw std::invalid_argument("visibility must be reference, adaptive or off");
            continue;
        }
        if (argument == "--size" && i + 1 < argc) {
            if (result.size) throw std::invalid_argument("only one window size is allowed");
            const std::string_view value(argv[++i]);
            const auto separator = value.find('x');
            int width = 0, height = 0;
            if (separator != std::string_view::npos) {
                const auto [widthEnd, widthError] = std::from_chars(
                    value.data(), value.data() + separator, width);
                const auto [heightEnd, heightError] = std::from_chars(
                    value.data() + separator + 1, value.data() + value.size(), height);
                if (widthError == std::errc{} && heightError == std::errc{} &&
                    widthEnd == value.data() + separator && heightEnd == value.data() + value.size() &&
                    width >= 64 && width <= 8192 && height >= 64 && height <= 8192) {
                    result.size = {width, height};
                    continue;
                }
            }
            throw std::invalid_argument("size must be WIDTHxHEIGHT, each from 64 to 8192");
        }
        if (argument == "--measure" && i + 1 < argc) {
            if (result.measure || !result.receipt.empty())
                throw std::invalid_argument("--measure supplies the receipt; use it once without --receipt");
            result.measure = true;
            result.receipt = argv[++i];
            if (!safeRelativePath(result.receipt))
                throw std::invalid_argument("measurement must be a project-relative path without traversal");
            continue;
        }
        if (argument == "--warmup" && i + 1 < argc) {
            if (result.warmupSpecified) throw std::invalid_argument("only one warmup is allowed");
            result.warmupSpecified = true;
            const std::string_view value(argv[++i]);
            const auto [end, error] = std::from_chars(
                value.data(), value.data() + value.size(), result.warmup);
            if (error == std::errc{} && end == value.data() + value.size() &&
                std::isfinite(result.warmup) && result.warmup >= 0.0)
                continue;
            throw std::invalid_argument("warmup must be finite and nonnegative");
        }
        if (argument == "--capture" && i + 1 < argc) {
            if (!result.capture.empty()) throw std::invalid_argument("only one capture is allowed");
            result.capture = argv[++i];
            if (!safeRelativePath(result.capture) || result.capture.extension() != ".ppm")
                throw std::invalid_argument("capture must be a project-relative .ppm path");
            continue;
        }
        if (argument == "--receipt" && i + 1 < argc) {
            if (!result.receipt.empty()) throw std::invalid_argument("only one receipt is allowed");
            result.receipt = argv[++i];
            if (!safeRelativePath(result.receipt))
                throw std::invalid_argument("receipt must be a project-relative path without traversal");
            continue;
        }
        if (argument == "--capture-at" && i + 1 < argc) {
            if (result.captureAtSpecified) throw std::invalid_argument("only one capture time is allowed");
            result.captureAtSpecified = true;
            const std::string_view value(argv[++i]);
            const auto [end, error] = std::from_chars(
                value.data(), value.data() + value.size(), result.captureAt);
            if (error == std::errc{} && end == value.data() + value.size() &&
                std::isfinite(result.captureAt) && result.captureAt >= 0.0)
                continue;
            throw std::invalid_argument("capture time must be finite and nonnegative");
        }
        if (argument == "--profile" && i + 1 < argc) {
            const std::string_view value(argv[++i]);
            if (value == "mapping") { result.questHigh = false; continue; }
            if (value == "quest-high") { result.questHigh = true; continue; }
            throw std::invalid_argument("profile must be mapping or quest-high");
        }
        if (argument == "--seconds" && i + 1 < argc) {
            const std::string_view value(argv[++i]);
            const auto [end, error] = std::from_chars(
                value.data(), value.data() + value.size(), result.seconds);
            if (error == std::errc{} && end == value.data() + value.size() &&
                std::isfinite(result.seconds) && result.seconds > 0.0)
                continue;
            throw std::invalid_argument("seconds must be finite and positive");
        }
        throw std::invalid_argument("unknown option or missing value; use --help");
    }
    if (result.hidden && result.seconds == 0.0)
        throw std::invalid_argument("--hidden requires --seconds for bounded shutdown");
    if (result.warmupSpecified && !result.measure)
        throw std::invalid_argument("--warmup requires --measure");
    if (result.measure && (result.seconds <= result.warmup || !result.capture.empty()))
        throw std::invalid_argument("measurement requires --seconds greater than warmup and a separate run from capture");
    if (result.captureAtSpecified && result.capture.empty())
        throw std::invalid_argument("--capture-at requires --capture");
    if (!result.capture.empty() && result.seconds > 0.0 && result.captureAt >= result.seconds)
        throw std::invalid_argument("capture time must be earlier than --seconds");
    if (result.receipt.empty() && !result.capture.empty())
        result.receipt = result.capture.string() + ".receipt.txt";
    if (!result.capture.empty() && result.capture == result.receipt)
        throw std::invalid_argument("capture and receipt paths must differ");
    return result;
}

// Open each path component without following symlinks. Exclusive creation also
// avoids overwriting an existing file or a hard link to a file outside the project.
std::FILE* openOutput(const std::filesystem::path& path) {
    if (!safeRelativePath(path)) return nullptr;
    int dir = ::open(MGFX_ROOM_PROJECT_ROOT, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) return nullptr;
    auto part = path.begin();
    const auto end = path.end();
    for (; part != end; ++part) {
        auto next = part;
        ++next;
        if (next == end) break;
        const int child = ::openat(dir, part->c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        ::close(dir);
        if (child < 0) return nullptr;
        dir = child;
    }
    if (part == end) { ::close(dir); return nullptr; }
    const int fd = ::openat(dir, part->c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
    ::close(dir);
    if (fd < 0) return nullptr;
    std::FILE* out = ::fdopen(fd, "wb");
    if (!out) ::close(fd);
    return out;
}

bool writePpm(const std::filesystem::path& path, const mgfx::vk::CaptureResult& image) {
    const bool bgra = image.format == VK_FORMAT_B8G8R8A8_SRGB || image.format == VK_FORMAT_B8G8R8A8_UNORM;
    const bool rgba = image.format == VK_FORMAT_R8G8B8A8_SRGB || image.format == VK_FORMAT_R8G8B8A8_UNORM;
    if ((!bgra && !rgba) || !image.pixels || image.width == 0 || image.height == 0 ||
        std::size_t(image.width) > std::numeric_limits<std::size_t>::max() / image.height / 4)
        return false;
    std::FILE* out = openOutput(path);
    if (!out) return false;
    bool ok = std::fprintf(out, "P6\n%u %u\n255\n", image.width, image.height) > 0;
    const std::size_t count = std::size_t(image.width) * image.height;
    std::array<unsigned char, 3 * 4096> rgb{};
    for (std::size_t start = 0; ok && start < count;) {
        const std::size_t batch = std::min<std::size_t>(count - start, rgb.size() / 3);
        for (std::size_t i = 0; i < batch; ++i) {
            const auto* pixel = image.pixels + 4 * (start + i);
            rgb[3 * i] = pixel[bgra ? 2 : 0];
            rgb[3 * i + 1] = pixel[1];
            rgb[3 * i + 2] = pixel[bgra ? 0 : 2];
        }
        ok = std::fwrite(rgb.data(), 3, batch, out) == batch;
        start += batch;
    }
    return std::fclose(out) == 0 && ok;
}

struct CaptureState {
    bool requested = false;
    bool succeeded = false;
    std::FILE* receipt = nullptr;
    ~CaptureState() { if (receipt) std::fclose(receipt); }
    bool closeReceipt() {
        if (!receipt) return true;
        auto* file = receipt;
        receipt = nullptr;
        return std::fclose(file) == 0;
    }
};

// This guard is destroyed before the callback's state, including on exceptions.
struct FinishCaptures {
    mgfx::vk::FrameLoop& loop;
    ~FinishCaptures() noexcept { (void)loop.finishCaptures(); }
};

// Declare after the room: GPU completion must precede destruction of its meshes
// even when recording throws. Unknown completion cannot authorize resource frees.
struct RetireRoom {
    mgfx::Engine& engine;
    ~RetireRoom() noexcept {
        const VkResult result = engine.waitIdleChecked();
        if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
            std::fputs("TV room: unable to retire GPU resources safely\n", stderr);
            std::terminate();
        }
    }
};
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::puts("Usage: mgfx_quest3_room [--profile mapping|quest-high] [--screen-off]\n"
                  "                       [--visibility reference|adaptive|off]\n"
                  "                       [--seconds N] [--hidden] [--size WIDTHxHEIGHT]\n"
                  "                       [--capture PATH.ppm [--capture-at N]] [--receipt PATH]\n"
                  "                       [--measure PATH [--warmup N]]\n"
                  "Static classic TV test card in a world-space room.\n"
                  "mapping: neutral HDR1, linear tonemap, fixed exposure (default).\n"
                  "quest-high: questHigh feature recipe, ACES, fixed exposure.\n"
                  "Visibility compares generic HZB policy on the same HDR recipe; off is not Direct presentation.\n"
                  "Desktop preparation only; not a Quest/XR performance result.\n"
                  "Hidden operation requires a finite --seconds duration.\n"
                  "Output paths are project-relative and must not already exist.\n"
                  "Measurement requires --seconds, excludes capture, and warms up for 1 second by default.\n"
                  "Size requests logical window dimensions; actual render extents are observed separately.\n"
                  "Captures default to a PATH.ppm.receipt.txt construction receipt.");
        return 0;
    }
    const auto options = parseOptions(argc, argv);

    mgfx::vk::Context::CreateInfo contextInfo{};
    contextInfo.title = "mGFX — classic TV test room";
    contextInfo.windowVisible = !options.hidden;
    if (options.hidden || options.size) {
        contextInfo.width = options.size ? options.size->first : 1280;
        contextInfo.height = options.size ? options.size->second : 720;
        contextInfo.desktopFullscreenWindowed = false;
        contextInfo.preferX11CurrentMode = false;
    }
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    mgfx::vk::Context context(contextInfo);
    mgfx::vk::Swapchain swapchain(context);
    mgfx::vk::FrameLoop::CreateInfo loopInfo{};
    loopInfo.gpuTiming = options.measure;
    mgfx::vk::FrameLoop frameLoop(context, swapchain, loopInfo);

    const auto profile = options.questHigh ? quest3_room::RoomProfile::QuestHigh
                                          : quest3_room::RoomProfile::Mapping;
    auto config = quest3_room::makeRoomConfig(profile, options.visibility);
    mgfx::Engine engine(context, swapchain, frameLoop, config);
    quest3_room::RoomScene room(engine);
    const RetireRoom retirement{engine};
    CaptureState capture;
    const FinishCaptures finishCaptures{frameLoop};
    std::optional<quest3_room::RoomMeasurements> measurements;
    if (options.measure) measurements.emplace();
    if (!options.receipt.empty()) {
        std::ostringstream snapshot;
        quest3_room::writeRoomProfileReceipt(snapshot, engine, context, profile,
                                            options.screenEnabled);
        snapshot << "  requested-visibility=" << quest3_room::roomVisibilityName(options.visibility) << '\n';
        snapshot << "  host=desktop-mono; hidden=" << options.hidden
                 << "; requested-window-policy=" << (options.hidden || options.size ? "sized" : "desktop-mode")
                 << "; requested-logical-size=" << contextInfo.width << 'x' << contextInfo.height << '\n';
        if (options.measure) {
            snapshot << "measurement-policy: total-loop-seconds=" << options.seconds
                     << "; warmup-seconds=" << options.warmup << "; capture=disabled\n"
                     << "  camera=origin-facing-negative-z; vertical-fov-degrees=65; near=0.1; far=20\n"
                     << "  whole-command-gpu-timing=requested; pass-timing=" << engine.gpuPassTimingEnabled()
                     << "; env-MGFX_GPU_TIMING=" << (std::getenv("MGFX_GPU_TIMING") != nullptr)
                     << "; env-MGFX_FRAME_TIMING=" << (std::getenv("MGFX_FRAME_TIMING") != nullptr)
                     << "; env-MGFX_FRAME_TRACE=" << (std::getenv("MGFX_FRAME_TRACE") != nullptr) << '\n'
#ifdef NDEBUG
                     << "  host-build-assertions=disabled\n";
#else
                     << "  host-build-assertions=enabled\n";
#endif
        }
        if (!snapshot) throw std::runtime_error("could not serialize construction receipt");
        const std::string text = snapshot.str();
        capture.receipt = openOutput(options.receipt);
        if (!capture.receipt || std::fwrite(text.data(), 1, text.size(), capture.receipt) != text.size() ||
            std::fflush(capture.receipt) != 0)
            throw std::runtime_error("could not write construction receipt");
    }

    const mgfx::Camera camera{
        .eye = mgfx::math::vec3(0.0f),
        .target = mgfx::math::vec3(0.0f, 0.0f, -3.8f),
        .fovYRad = mgfx::math::radians(65.0f),
        .znear = 0.1f,
        .zfar = 20.0f,
    };
    std::printf("TV room: profile=%s; visibility=%s; source=classic-card-v1; screen=%s; desktop mono HDR1\n",
                options.questHigh ? "quest-high-fixed-exposure" : "mapping",
                quest3_room::roomVisibilityName(options.visibility),
                options.screenEnabled ? "on" : "off");
    const auto start = std::chrono::steady_clock::now();
    const char* runStatus = "window-closed";
    std::exception_ptr runFailure;
    std::optional<double> firstMeasuredCall;
    double lastMeasuredCallEnd = 0.0;
    const mgfx::RenderFrameSubmissionObservation missingSubmission{};
    try {
        while (!context.shouldClose()) {
            const double elapsed = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - start).count();
            if (options.seconds > 0.0 && elapsed >= options.seconds) { runStatus = "duration-reached"; break; }
            context.pollEvents();
            if (context.shouldClose()) break;
            if (!options.capture.empty() && !capture.requested && elapsed >= options.captureAt) {
                const auto admission = frameLoop.requestCaptureOutcome([&](const mgfx::vk::CaptureOutcome& result) {
                    try {
                        const bool ready = result.status == mgfx::vk::CaptureStatus::Completed && result.submitted;
                        const bool written = ready && writePpm(options.capture, result.image);
                        const char* status = result.status == mgfx::vk::CaptureStatus::Completed ? "completed" :
                            result.status == mgfx::vk::CaptureStatus::Cancelled ? "cancelled" : "failed";
                        const bool receipted = capture.receipt &&
                            std::fprintf(capture.receipt,
                                "capture-readback-status=%s; submitted=%d; submission=%llu; format=%d; extent=%ux%u; "
                                "image-write=%s; readback-issue=%d; presentation=unknown\n",
                                status, int(result.submitted), static_cast<unsigned long long>(result.submissionSerial),
                                int(result.image.format), result.image.width, result.image.height,
                                written ? "completed" : ready ? "failed" : "not-attempted",
                                int(result.readbackIssue)) > 0 && std::fflush(capture.receipt) == 0;
                        capture.succeeded = written && receipted;
                    } catch (...) {
                        capture.succeeded = false;
                    }
                    if (!capture.succeeded) std::fputs("TV room: capture failed or was cancelled\n", stderr);
                });
                if (admission == mgfx::vk::CaptureAdmission::Accepted) capture.requested = true;
                else if (admission != mgfx::vk::CaptureAdmission::Busy)
                    throw std::runtime_error("capture request rejected");
            }
            const auto callStart = measurements ? std::chrono::steady_clock::now() : start;
            const double callElapsed = measurements
                ? std::chrono::duration<double>(callStart - start).count() : elapsed;
            // Polling can consume the remainder of the budget. Admit by call start,
            // never classify a warmup call using its later retirement time.
            if (options.seconds > 0.0 && callElapsed >= options.seconds) {
                runStatus = "duration-reached";
                break;
            }
            const auto outcome = engine.runFrame(camera, [&](mgfx::Drawable& draw) {
                room.draw(draw, options.screenEnabled);
            });
            if (measurements && callElapsed >= options.warmup) {
                const auto callEnd = std::chrono::steady_clock::now();
                const double callSeconds = std::chrono::duration<double>(callEnd - callStart).count();
                if (!firstMeasuredCall) firstMeasuredCall = callElapsed;
                lastMeasuredCallEnd = std::chrono::duration<double>(callEnd - start).count();
                const auto& submitted = engine.lastRenderSubmissionObservation();
                // This join uses graphics lifetime serials only. Timestamp IDs are
                // a different domain and are matched inside the collector.
                measurements->observe(callSeconds, frameLoop.lastTimingSample(),
                    submitted.submissionSerial == frameLoop.lastSubmittedSerial()
                        ? submitted : missingSubmission, engine.cullingAdmission());
                if (measurements->capacityExceeded()) { runStatus = "sample-capacity-exceeded"; break; }
            }
            if (mgfx::vk::frameOutcomeRequiresHostRecovery(outcome))
                throw std::runtime_error("native host recovery required; restart the room sample");
            if (!mgfx::vk::frameOutcomeSubmitted(outcome))
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    } catch (...) {
        // Engine can throw before FrameLoop refreshes its timing sample. Keep
        // completed observations and omit this call rather than reuse stale facts.
        runFailure = std::current_exception();
        runStatus = "interrupted";
    }
    const double loopSeconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - start).count();
    if (measurements) {
        std::ostringstream report;
        report << "measurement-loop-status=" << runStatus << "; actual-loop-seconds=" << loopSeconds
               << "; shutdown-and-report-serialization=excluded\n"
               << "  completion-requires-zero-process-exit=true; shutdown-not-yet-qualified=true\n"
               << "  throwing-runFrame-call-details=omitted; returned-recovery-outcomes=retained\n";
        if (firstMeasuredCall)
            report << "  first-measured-call-start=" << *firstMeasuredCall
                   << "; last-measured-call-end=" << lastMeasuredCallEnd
                   << "; window-rule=call-start-in-[warmup,total); last-call-may-overrun=true\n";
        else report << "  measured-call-window=unavailable\n";
        measurements->write(report);
        const std::string text = report.str();
        if (!report || !capture.receipt ||
            std::fwrite(text.data(), 1, text.size(), capture.receipt) != text.size() ||
            std::fflush(capture.receipt) != 0)
            throw std::runtime_error("could not write measurement receipt");
    }
    if (frameLoop.finishCaptures() != VK_SUCCESS)
        throw std::runtime_error("capture retirement failed");
    if (!capture.closeReceipt()) throw std::runtime_error("could not close receipt");
    if (runFailure) std::rethrow_exception(runFailure);
    if (measurements && (!measurements->hasSubmissions() || measurements->capacityExceeded()))
        throw std::runtime_error("measurement incomplete: no accepted submissions or sample capacity exceeded");
    if (measurements && std::string_view(runStatus) != "duration-reached")
        throw std::runtime_error("measurement ended before its requested duration");
    if (!options.capture.empty() && (!capture.requested || !capture.succeeded)) {
        std::fputs("TV room: requested capture was not completed\n", stderr);
        return 1;
    }
    engine.waitIdle();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "TV room: %s\n", error.what());
    return 1;
}
