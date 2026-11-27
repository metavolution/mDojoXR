#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

#include "../InspectionTourCapture.h"

namespace {
using namespace mgfx::proc2b_showcase;
namespace vk = mgfx::vk;
namespace fs = std::filesystem;
int checks = 0, failures = 0;
void require(bool value, const char* message) {
    ++checks;
    if (!value) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}
std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
struct Fixture {
    fs::path path;
    Fixture() {
        const fs::path parent("build/audit/proc2b-inspection-tour-contract");
        fs::create_directories(parent);
        path = parent / ("run " + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (!fs::create_directory(path)) throw std::runtime_error("fixture directory collision");
    }
    ~Fixture() { std::error_code error; fs::remove_all(path, error); }
};
const std::string content(64, 'a');
const std::array<std::uint8_t, 8> pixels{1, 2, 3, 255, 5, 6, 7, 255};

struct Interruption {
    vk::FrameOutcome outcome;
    bool submitted;
};
// Independent event cases: do not derive expected submission from the predicate
// used by the production tour. Surface/device faults are host-terminal here.
constexpr std::array interruptions{
    Interruption{vk::FrameOutcome::SkippedZeroExtent, false},
    Interruption{vk::FrameOutcome::SkippedSwapchainRecreated, false},
    Interruption{vk::FrameOutcome::SkippedRenderTargetRebuildFailed, false},
    Interruption{vk::FrameOutcome::SkippedImageUnavailable, false},
    Interruption{vk::FrameOutcome::SkippedPresentationUnavailable, false},
    Interruption{vk::FrameOutcome::SubmittedPresentationSkipped, true},
    Interruption{vk::FrameOutcome::SubmittedSwapchainRecreated, true},
    Interruption{vk::FrameOutcome::SubmittedSwapchainRecreationDeferred, true}};

vk::CaptureOutcome image(VkFormat format = VK_FORMAT_R8G8B8A8_UNORM) {
    vk::CaptureOutcome result;
    result.status = vk::CaptureStatus::Completed;
    result.submitted = true;
    result.image = {2, 1, format, pixels.data()};
    result.workload.renderer = 7;
    result.workload.sceneWidth = 1600;
    result.workload.sceneHeight = 900;
    result.workload.qualityTier = 3;
    result.workload.renderRecipe.known = true;
    result.workload.renderRecipe.presentation.path = mgfx::PresentationPath::DirectForward;
    result.workload.renderRecipe.presentation.samples = 4;
    result.workload.renderRecipe.outputColorFormat = static_cast<std::uint32_t>(format);
    return result;
}

struct ExpectedCamera {
    std::array<float, 3> eye, target;
};
// Independent authored values, not calls to InspectionViewControl or a copy
// of its placement algorithm. The second table is floorY=2.5, centerZ=12.
constexpr std::array defaultCameras{
    ExpectedCamera{{0, 1.65f, 4.5f}, {0, 1.35f, -5}},
    ExpectedCamera{{-4.2f, 1.35f, -4}, {-6.3f, 1.3f, -6}},
    ExpectedCamera{{0, 1.65f, 1}, {0, 5, -3}},
    ExpectedCamera{{0, 1.4f, 1}, {0, 0, -6}}};
constexpr std::array translatedCameras{
    ExpectedCamera{{0, 4.15f, 18.5f}, {0, 3.85f, 9}},
    ExpectedCamera{{-4.2f, 3.85f, 10}, {-6.3f, 3.8f, 8}},
    ExpectedCamera{{0, 4.15f, 15}, {0, 7.5f, 11}},
    ExpectedCamera{{0, 3.9f, 15}, {0, 2.5f, 8}}};

void requireCamera(const mgfx::Camera& camera, const ExpectedCamera& expected) {
    for (unsigned axis = 0; axis < 3; ++axis) {
        require(camera.eye[axis] == expected.eye[axis], "camera eye matches independent authored coordinates");
        require(camera.target[axis] == expected.target[axis], "camera target matches independent authored coordinates");
        require(camera.up[axis] == (axis == 1 ? 1.0f : 0.0f), "camera retains authored up direction");
    }
    require(std::abs(camera.fovYRad - 0.9599310885968813f) < 1e-6f &&
                camera.znear == 0.1f && camera.zfar == 100.0f,
            "camera retains 55-degree vertical FOV and authored clipping distances");
    const auto forward = camera.target - camera.eye;
    const auto side = glm::cross(forward, camera.up);
    require(glm::dot(forward, forward) > 0 && glm::dot(side, side) > 0,
            "admitted camera has a nonsingular look-at basis");
    const auto view = glm::lookAt(camera.eye, camera.target, camera.up);
    bool finite = true;
    for (unsigned column = 0; column < 4; ++column)
        for (unsigned row = 0; row < 4; ++row)
            finite = finite && std::isfinite(view[column][row]);
    require(finite, "admitted camera view matrix remains finite");
}

void requireCameraManifest(const std::string& manifest, const std::array<ExpectedCamera, 4>& expected) {
    constexpr std::array names{"front", "garden", "ceiling", "floor"};
    for (unsigned stop = 0; stop < names.size(); ++stop) {
        const auto begin = manifest.find("\n" + std::string(names[stop]) + "\t");
        require(begin != std::string::npos, "camera manifest row is present");
        if (begin == std::string::npos) continue;
        const auto end = manifest.find('\n', begin + 1);
        std::istringstream row(manifest.substr(begin + 1, end - begin - 1));
        std::vector<std::string> fields;
        for (std::string field; std::getline(row, field, '\t');) fields.push_back(std::move(field));
        require(fields.size() == 26, "camera manifest has the independent v2 column count");
        if (fields.size() != 26) continue;
        for (unsigned axis = 0; axis < 6; ++axis) {
            std::istringstream value(fields[17 + axis]);
            value.imbue(std::locale::classic());
            double parsed = 0;
            value >> parsed;
            const auto coordinate = axis < 3 ? expected[stop].eye[axis] : expected[stop].target[axis - 3];
            require(!value.fail() && value.peek() == std::char_traits<char>::eof() &&
                        parsed == static_cast<double>(coordinate),
                    "manifest records exact prepared float endpoints at its existing decimal precision");
        }
    }
}

void preparedCameraRejection(Fixture& fixture) {
    // At 2^27, upward float spacing is 16 and downward spacing is 8. Front's
    // z endpoints still differ by 8, but Ceiling's +1/-3 both round to 2^27.
    // Its y-only forward direction is parallel to up: a later stop must reject
    // the complete tour even though the first stop is renderable.
    constexpr float lateCollapse = 134217728.0f;
    const auto front = InspectionViewControl(InspectionViewControl::View::Front).camera(0, 0, lateCollapse);
    requireCamera(front, {{0, 1.65f, 134217728.0f}, {0, 1.35f, 134217720.0f}});
    const auto ceiling = InspectionViewControl(InspectionViewControl::View::Ceiling).camera(0, 0, lateCollapse);
    require(ceiling.eye.z == lateCollapse && ceiling.target.z == lateCollapse &&
                ceiling.eye.x == ceiling.target.x && ceiling.eye.y != ceiling.target.y,
            "late-stop fixture specifically collapses Ceiling onto its up axis");

    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float maximum = std::numeric_limits<float>::max();
    const std::array frames{
        std::array{nan, -2.0f}, std::array{infinity, -2.0f}, std::array{-infinity, -2.0f},
        std::array{0.0f, nan}, std::array{0.0f, infinity}, std::array{0.0f, -infinity},
        std::array{0.0f, maximum}, std::array{0.0f, -maximum},
        std::array{0.0f, lateCollapse}, std::array{0.0f, 1073741824.0f},
        std::array{maximum, maximum}};
    unsigned index = 0;
    for (const auto& frame : frames) {
        const auto parent = fixture.path / ("invalid-camera-" + std::to_string(index++));
        const auto output = parent / "tour";
        const auto rejected = [&] {
            bool invalid = false;
            try { InspectionTourCapture capture(output, content, 1, frame[0], frame[1]); }
            catch (const std::invalid_argument&) { invalid = true; }
            require(invalid, "invalid camera placement rejects with invalid_argument");
        };
        rejected();
        require(!fs::exists(parent), "every camera is admitted before even creating its output parent");
        fs::create_directories(parent);
        const auto sentinel = parent / "keep.txt";
        { std::ofstream marker(sentinel, std::ios::binary); marker << "keep prior evidence"; }
        rejected();
        require(!fs::exists(output) && read(sentinel) == "keep prior evidence" &&
                    std::distance(fs::directory_iterator(parent), fs::directory_iterator{}) == 1,
                "camera rejection leaves existing evidence and directory contents untouched");
    }
}

void requireDiscarded(const std::string& manifest, const char* view, unsigned expected) {
    const auto begin = manifest.find("\n" + std::string(view) + "\t");
    if (begin == std::string::npos) { require(false, "provenance row is present"); return; }
    const auto end = manifest.find('\n', begin + 1);
    const auto tab = manifest.rfind('\t', end);
    require(end != std::string::npos && tab > begin &&
                manifest.substr(tab + 1, end - tab - 1) == std::to_string(expected),
            "each view records its own exact discarded-attempt count");
}

void schedule() {
    InspectionTour tour(2);
    require(!tour.ready() && !tour.beginCapture(), "capture needs settled presentation");
    for (auto skipped : {vk::FrameOutcome::SkippedZeroExtent, vk::FrameOutcome::SkippedImageUnavailable,
                         vk::FrameOutcome::SubmittedPresentationSkipped,
                         vk::FrameOutcome::SubmittedSwapchainRecreated}) tour.observe(skipped);
    require(!tour.ready(), "skips and uncertain presentations cannot settle a view");
    for (unsigned stop = 0; stop < 4; ++stop) {
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        require(!tour.ready(), "one confirmed frame is insufficient");
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        require(tour.ready() && tour.stop() == stop && tour.beginCapture(), "settled stop admits capture");
        require(!tour.beginCapture(), "readback cannot be admitted twice");
        tour.captureCompleted(true);
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        require(tour.stop() == stop && tour.phase() == InspectionTour::Phase::Captured,
                "callback and its delivering frame cannot advance camera or settle next view");
        tour.advance();
    }
    require(tour.phase() == InspectionTour::Phase::Complete && !tour.ready(), "tour completes exactly four stops");
    tour.advance(); tour.captureCompleted(false);
    require(tour.phase() == InspectionTour::Phase::Complete, "late callbacks cannot change completion");
    for (unsigned invalid : {0u, 121u, std::numeric_limits<unsigned>::max()}) {
        try { InspectionTour bad(invalid); require(false, "bad settle budget accepted"); }
        catch (const std::invalid_argument&) { require(true, "bad settle budget rejected"); }
    }
}

void consecutiveSettling() {
    for (const auto interruption : interruptions) {
        InspectionTour tour(2);
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        tour.observe(interruption.outcome);
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        require(!tour.ready() && !tour.beginCapture(),
                "interrupted settling needs two new consecutive confirmations");
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        require(tour.ready(), "two fresh confirmations settle the same stop");
        tour.observe(interruption.outcome);
        require(!tour.ready() && !tour.beginCapture(), "interruption withdraws existing readiness");
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        require(!tour.ready(), "withdrawn readiness cannot reuse prior settling credit");
        tour.observe(vk::FrameOutcome::SubmittedPresented);
        require(tour.ready() && tour.stop() == 0, "settling interruptions do not advance the stop");
    }
}

void interruptedReadbacks(Fixture& fixture) {
    unsigned run = 0;
    for (const auto interruption : interruptions) {
        const auto output = fixture.path / ("retry-" + std::to_string(run++));
        InspectionTourCapture capture(output, content, 2, 0, -2);
        vk::CaptureLifecycle lifecycle(1);
        const auto frame = image();
        constexpr std::array names{"front", "garden", "ceiling", "floor"};
        for (unsigned stop = 0; stop < names.size(); ++stop) {
            requireCamera(capture.camera(), defaultCameras[stop]);
            require(std::string(capture.label()) == names[stop], "only the host boundary advances the view");
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.beginCapture(), "settled interrupted attempt admits once");
            require(lifecycle.request([&](const vk::CaptureOutcome& result) { capture.readback(result); }) ==
                        vk::CaptureAdmission::Accepted, "real callback owner admits interrupted attempt");
            const auto camera = capture.camera();
            if (interruption.submitted) {
                capture.noteDrawTime(10 + stop, 1 + stop);
                require(lifecycle.beginRecording(0, frame.image, frame.workload), "uncertain attempt records");
                lifecycle.markSubmitted(0);
            }
            capture.observe(interruption.outcome);
            capture.advance(); // A queued/submitted callback still owns this stop.
            require(!capture.ready() && !capture.beginCapture() &&
                        capture.camera().eye == camera.eye && capture.camera().target == camera.target,
                    "an interrupted outstanding attempt cannot readmit or change camera");
            if (!interruption.submitted) {
                require(lifecycle.queued(), "non-submitting skip retains the queued callback");
                capture.noteDrawTime(20 + stop, 2 + stop);
                require(lifecycle.beginRecording(0, frame.image, frame.workload), "resumed attempt records");
                lifecycle.markSubmitted(0);
            }
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            lifecycle.complete(0, pixels.data()); // Later frame's preparation.
            capture.noteDrawTime(999, 999);
            capture.observe(vk::FrameOutcome::SubmittedPresented); // Its delivering frame.
            const auto ppm = output / (std::string(names[stop]) + ".ppm");
            require(!capture.failed() && !capture.ready() && !capture.complete() &&
                        std::string(capture.label()) == names[stop],
                    "discard callback and delivering frame cannot settle or advance a retry");
            require(!fs::exists(ppm) && !fs::exists(ppm.string() + ".pending") &&
                        !fs::exists(output / "tour.tsv") && !fs::exists(output / "tour.pending.tsv"),
                    "discarded attempts, including final stop, publish no image or manifest");
            require(!lifecycle.queued() && !lifecycle.submitted(0), "discard drains callback storage");

            capture.advance();
            require(!capture.ready() && std::string(capture.label()) == names[stop],
                    "boundary retries the same camera without settling credit");
            requireCamera(capture.camera(), defaultCameras[stop]);
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(!capture.ready() && !capture.beginCapture(), "retry needs the entire fresh settle interval");
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.beginCapture(), "retry admits after full fresh settling");
            require(lifecycle.request([&](const vk::CaptureOutcome& result) { capture.readback(result); }) ==
                        vk::CaptureAdmission::Accepted, "discard did not close future capture admission");
            capture.noteDrawTime(100 + stop, 10 + stop);
            require(lifecycle.beginRecording(0, frame.image, frame.workload), "fresh retry records");
            lifecycle.markSubmitted(0);
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            // A later skip cannot invalidate the already-confirmed target frame.
            capture.noteDrawTime(999, 999);
            capture.observe(interruption.outcome);
            lifecycle.complete(0, pixels.data());
            require(read(ppm) == "P6\n2 1\n255\n" + std::string("\1\2\3\5\6\7", 6),
                    "confirmed retry survives later interruption with exact original pixels");
            require(std::string(capture.label()) == names[stop] && !capture.complete() &&
                        !fs::exists(output / "tour.tsv"), "successful callback still waits for host boundary");
            capture.advance();
        }
        require(capture.complete() && !capture.failed(), "exactly four successful retries complete the bundle");
        requireCamera(capture.camera(), defaultCameras.back());
        const auto manifest = read(output / "tour.tsv");
        requireCameraManifest(manifest, defaultCameras);
        for (unsigned stop = 0; stop < names.size(); ++stop) {
            requireDiscarded(manifest, names[stop], 1);
            require(manifest.find("\t" + std::to_string(100 + stop) + "\t" +
                                 std::to_string(10 + stop) + "\t") != std::string::npos,
                    "each retry binds its fresh first-submission clocks");
        }
        require(manifest.find("\t999\t") == std::string::npos,
                "later draw/callback times cannot relabel accepted capture clocks");
    }
}

void interruptedTerminalReadbacks(Fixture& fixture) {
    for (auto status : {vk::CaptureStatus::Failed, vk::CaptureStatus::Cancelled}) {
        for (bool submitted : {false, true}) {
            const auto output = fixture.path / ("terminal-" + std::to_string(static_cast<int>(status)) +
                                                (submitted ? "-submitted" : "-queued"));
            InspectionTourCapture capture(output, content, 1, 0, -2);
            vk::CaptureLifecycle lifecycle(1);
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.beginCapture(), "terminal interruption fixture admits capture");
            require(lifecycle.request([&](const vk::CaptureOutcome& result) { capture.readback(result); }) ==
                        vk::CaptureAdmission::Accepted, "terminal fixture owns callback");
            capture.observe(vk::FrameOutcome::SkippedZeroExtent);
            if (submitted) {
                const auto frame = image();
                capture.noteDrawTime(1, 1);
                require(lifecycle.beginRecording(0, frame.image, frame.workload), "terminal fixture records");
                lifecycle.markSubmitted(0);
                capture.observe(vk::FrameOutcome::SubmittedPresented);
            }
            lifecycle.stop(status);
            capture.advance();
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.failed() && !capture.complete() && !capture.beginCapture() &&
                        !fs::exists(output / "front.ppm") && !fs::exists(output / "tour.tsv"),
                    "failed/cancelled readbacks stay terminal even when a retry was wanted");
        }
    }
}

void interruptedFinalRetirement(Fixture& fixture) {
    const auto output = fixture.path / "final-retirement";
    InspectionTourCapture capture(output, content, 1, 0, -2);
    vk::CaptureLifecycle lifecycle(1);
    const auto frame = image();
    for (unsigned stop = 0; stop < 4; ++stop) {
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        require(capture.beginCapture(), "retirement fixture admits settled stop");
        require(lifecycle.request([&](const vk::CaptureOutcome& result) { capture.readback(result); }) ==
                    vk::CaptureAdmission::Accepted, "retirement fixture owns callback");
        capture.noteDrawTime(1, 1);
        require(lifecycle.beginRecording(0, frame.image, frame.workload), "retirement fixture records");
        lifecycle.markSubmitted(0);
        capture.observe(stop == 3 ? vk::FrameOutcome::SubmittedSwapchainRecreated :
                                   vk::FrameOutcome::SubmittedPresented);
        if (stop != 3) lifecycle.complete(0, pixels.data());
        else {
            const auto retired = lifecycle.finishAfterRetirement(
                [] { return VK_SUCCESS; }, [](std::size_t) { return pixels.data(); });
            require(retired == VK_SUCCESS, "native retirement can succeed for a discarded last capture");
        }
        capture.advance();
    }
    require(!capture.complete() && !capture.failed() && !capture.ready() &&
                std::string(capture.label()) == "floor" && !fs::exists(output / "floor.ppm") &&
                !fs::exists(output / "tour.tsv"),
            "successful shutdown retirement cannot turn discarded final capture into a complete tour");
}

void bundle(Fixture& fixture) {
    const auto output = fixture.path / "complete bundle";
    InspectionTourCapture capture(output, content, 1, 2.5f, 12.0f,
                                  {false, false, false, true, 0.5f, 2.0f, 1.0f});
    for (unsigned stop = 0; stop < 4; ++stop) {
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        require(capture.ready() && capture.beginCapture(), "capture admits after settle");
        const auto camera = capture.camera();
        requireCamera(camera, translatedCameras[stop]);
        auto detached = capture.camera();
        detached.eye.x += 100;
        detached.target.z -= 100;
        requireCamera(capture.camera(), translatedCameras[stop]);
        capture.noteDrawTime(1.25 + stop, 0.5f + stop);
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        capture.noteDrawTime(999, 999); // Later delivery must not relabel either clock.
        capture.readback(image(stop % 2 ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM));
        const auto path = output / (std::string(capture.label()) + ".ppm");
        const auto before = read(path);
        capture.readback(image());
        requireCamera(capture.camera(), translatedCameras[stop]);
        require(read(path) == before, "duplicate readback cannot overwrite a published view");
        const auto expectedRgb = stop % 2 ? std::string("\3\2\1\7\6\5", 6) : std::string("\1\2\3\5\6\7", 6);
        require(before == "P6\n2 1\n255\n" + expectedRgb, "PPM preserves exact RGBA/BGRA channel semantics");
        require(!fs::exists(output / "tour.tsv"), "partial review must not publish a complete manifest");
        capture.advance();
    }
    require(capture.complete() && !capture.failed(), "four readbacks publish a complete bundle");
    requireCamera(capture.camera(), translatedCameras.back());
    const auto manifest = read(output / "tour.tsv");
    requireCameraManifest(manifest, translatedCameras);
    require(manifest.starts_with("# proc2b.inspection-tour.v2\n") &&
                manifest.find("# settleFrames\t1\n") != std::string::npos &&
                manifest.find("fnv1a64\tdiscardedAttempts\n") != std::string::npos,
            "v2 manifest records requested settling and the explicit discard column");
    for (const auto* view : {"front", "garden", "ceiling", "floor"}) requireDiscarded(manifest, view, 0);
    require(manifest.find(content) != std::string::npos && manifest.find("garden\tgarden.ppm\t7\t2\t1\t1600\t900") != std::string::npos,
            "manifest binds content, view, native renderer and actual extents");
    require(manifest.find("\t1.25\t0.5\t") != std::string::npos && manifest.find("\t999\t") == std::string::npos,
            "manifest keeps original binary64 living and binary32 wind times instead of callback time");
    require(manifest.find("# animate\t0\n") != std::string::npos &&
                manifest.find("# windControl\t1\n") != std::string::npos &&
                manifest.find("# pulsePath\tpingpong\n") != std::string::npos &&
                manifest.find("# intensity\t0.5\n") != std::string::npos &&
                manifest.find("qualityTier\tviews\tpath\tsamples\tfxaa\ttaa\tautoExposure") != std::string::npos,
            "bundle records animation controls and native render policy");
    require(manifest.find("\t17\t8487318460197084212\t0\n") != std::string::npos,
            "bundle records the independently specified PPM byte count and FNV fixture hash");
    require(!fs::exists(output / "tour.pending.tsv"), "only a closed complete manifest is published");
    capture.advance();
    requireCamera(capture.camera(), translatedCameras.back());
    require(read(output / "tour.tsv") == manifest, "completed bundle publication is idempotent");
    try { InspectionTourCapture existing(output, content, 1, 0, -2); require(false, "existing bundle accepted"); }
    catch (const std::invalid_argument&) { require(read(output / "tour.tsv") == manifest, "existing bundle preserved"); }
}

void repeatedDiscardProvenance(Fixture& fixture) {
    const auto output = fixture.path / "repeated-discards";
    InspectionTourCapture capture(output, content, 2, 0, -2);
    for (unsigned stop = 0; stop < 4; ++stop) {
        for (unsigned attempt = 0; attempt <= stop; ++attempt) {
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.beginCapture(), "provenance attempt admits after settling");
            capture.noteDrawTime(1, 1);
            if (attempt < stop) {
                capture.observe(vk::FrameOutcome::SubmittedPresentationSkipped);
                capture.readback(image());
                capture.readback(image()); // Duplicate completion must not double-count.
                require(!capture.ready() && !capture.complete(), "discard cannot finish the tour");
            } else {
                capture.observe(vk::FrameOutcome::SubmittedPresented);
                capture.readback(image());
            }
            capture.advance();
        }
    }
    require(capture.complete() && !capture.failed(), "repeated same-view retries can complete");
    const auto manifest = read(output / "tour.tsv");
    require(manifest.find("# settleFrames\t2\n") != std::string::npos, "nondefault settling is retained");
    constexpr std::array names{"front", "garden", "ceiling", "floor"};
    for (unsigned stop = 0; stop < names.size(); ++stop) requireDiscarded(manifest, names[stop], stop);
}

void imageBytePlanning() {
    using inspection_tour_detail::planPpm;
    constexpr std::uint64_t cap = 32ull * 1024 * 1024;
    require(kInspectionTourMaxImageBytes == cap, "producer retains the reader's fixed 32 MiB policy");
    const auto tiny = planPpm(2, 1, 0);
    require(tiny && tiny->bytes == 17 && tiny->headerBytes == 11 &&
                std::string(tiny->header.data(), tiny->headerBytes) == "P6\n2 1\n255\n",
            "planned encoded size includes the exact P6 header and RGB bytes");
    const auto exact = planPpm(2, 1, cap - 17);
    require(exact && exact->bytes == 17, "exact remaining-byte fit is admitted");
    require(!planPpm(2, 1, cap - 16), "one encoded byte over remaining budget rejects");
    require(!planPpm(2, 1, cap) && !planPpm(2, 1, cap + 1) &&
                !planPpm(2, 1, std::numeric_limits<std::uint64_t>::max()),
            "exhausted or invalid committed totals cannot underflow remaining capacity");
    for (const auto dimensions : {std::array{0u, 1u}, std::array{1u, 0u},
                                  std::array{8193u, 1u}, std::array{1u, 8193u},
                                  std::array{std::numeric_limits<unsigned>::max(),
                                             std::numeric_limits<unsigned>::max()}})
        require(!planPpm(dimensions[0], dimensions[1], 0), "invalid edges reject before pixel-product arithmetic");
    require(!planPpm(8192, 8192, 0), "valid maximum edges still require encoded-byte admission");
    for (auto edge : {1920u, 2048u}) {
        std::uint64_t used = 0;
        unsigned admitted = 0;
        const auto height = edge == 1920 ? 1080u : 2048u;
        for (unsigned view = 0; view < 4; ++view) {
            const auto plan = planPpm(edge, height, used);
            if (!plan) break;
            used += plan->bytes;
            ++admitted;
        }
        require(admitted == (edge == 1920 ? 4u : 2u) && used <= cap,
                "four Full HD views fit; four 2048-square views cannot complete");
    }
}

void imageBudgetPublication(Fixture& fixture) {
    const auto output = fixture.path / "image-budget";
    InspectionTourCapture capture(output, content, 1, 0, -2);
    // One reusable 16 MiB RGBA buffer exercises the real callback/IO boundary.
    // Large arithmetic limits above need no buffers; only two 12 MiB PPMs write.
    const std::vector<std::uint8_t> rgba(2048u * 2048u * 4u, 7);
    auto frame = image();
    frame.image = {2048, 2048, VK_FORMAT_R8G8B8A8_UNORM, rgba.data()};
    frame.workload.sceneWidth = frame.workload.sceneHeight = 2048;

    capture.observe(vk::FrameOutcome::SubmittedPresented);
    require(capture.beginCapture(), "budget discard fixture admits its first attempt");
    capture.noteDrawTime(1, 1);
    capture.observe(vk::FrameOutcome::SubmittedPresentationSkipped);
    capture.readback(frame);
    capture.readback(frame);
    capture.advance();
    require(!capture.failed() && !fs::exists(output / "front.ppm"), "discarded duplicate spends no image budget");

    for (unsigned stop = 0; stop < 2; ++stop) {
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        require(capture.beginCapture(), "both within-budget images admit after the discarded attempt");
        capture.noteDrawTime(2 + stop, 2 + stop);
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        capture.readback(frame);
        capture.readback(frame); // A duplicate must not spend another 12 MiB.
        require(!capture.failed(), "successful and duplicate callbacks preserve remaining budget");
        capture.advance();
    }
    const auto front = read(output / "front.ppm");
    require(front.size() == 12'582'929 && read(output / "garden.ppm") == front,
            "two admitted images contain the exact planned 2048-square PPM bytes");
    const auto pending = output / "ceiling.ppm.pending";
    { std::ofstream marker(pending); marker << "must not open"; }
    capture.observe(vk::FrameOutcome::SubmittedPresented);
    require(capture.beginCapture(), "third view reaches the byte-admission boundary");
    capture.noteDrawTime(4, 4);
    capture.observe(vk::FrameOutcome::SubmittedPresented);
    capture.readback(frame);
    capture.advance();
    require(capture.failed() && !capture.complete() &&
                std::string(capture.error()).find("byte budget") != std::string::npos,
            "aggregate overflow is terminal and explicitly diagnosed");
    require(!fs::exists(output / "ceiling.ppm") && read(pending) == "must not open" &&
                !fs::exists(output / "tour.tsv") && !fs::exists(output / "tour.pending.tsv"),
            "over-budget readback cannot open pending output or publish a completed bundle");
    require(read(output / "front.ppm") == front && read(output / "garden.ppm") == front,
            "budget rejection preserves prior published images byte-for-byte");
}

void rendererGenerationPublication(Fixture& fixture) {
    constexpr std::array names{"front", "garden", "ceiling", "floor"};
    for (unsigned changedStop = 1; changedStop < names.size(); ++changedStop) {
        const auto output = fixture.path / ("renderer-change-" + std::to_string(changedStop));
        InspectionTourCapture capture(output, content, 1, 0, -2);
        std::vector<std::string> committed;
        for (unsigned stop = 0; stop < changedStop; ++stop) {
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.beginCapture(), "generation fixture admits its consistent prefix");
            capture.noteDrawTime(1, 1);
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            capture.readback(image());
            committed.push_back(read(output / (std::string(names[stop]) + ".ppm")));
            capture.advance();
        }
        const auto path = output / (std::string(names[changedStop]) + ".ppm");
        const auto pending = path.string() + ".pending";
        { std::ofstream marker(pending); marker << "generation guard must not open"; }
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        require(capture.beginCapture(), "generation-changing view reaches readback admission");
        capture.noteDrawTime(2, 2);
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        auto changed = image();
        changed.workload.renderer = 8;
        capture.readback(changed);
        require(capture.failed() && std::string(capture.error()).find("renderer generation") != std::string::npos,
                "mixed renderer generation is rejected immediately");
        capture.readback(image()); // A correct late callback cannot revive a failed attempt.
        capture.advance(); capture.advance();
        require(capture.failed() && !capture.complete() && !capture.beginCapture() &&
                    !fs::exists(path) && read(pending) == "generation guard must not open" &&
                    !fs::exists(output / "tour.tsv") && !fs::exists(output / "tour.pending.tsv"),
                "generation failure is terminal before image IO or complete-manifest publication");
        for (unsigned stop = 0; stop < changedStop; ++stop)
            require(read(output / (std::string(names[stop]) + ".ppm")) == committed[stop],
                    "generation rejection preserves every earlier accepted image");
    }

    const auto output = fixture.path / "discarded-generations";
    InspectionTourCapture capture(output, content, 1, 0, -2);
    for (unsigned stop = 0; stop < names.size(); ++stop) {
        if (stop < 2) {
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.beginCapture(), "discarded generation fixture admits its attempt");
            capture.noteDrawTime(1, 1);
            capture.observe(vk::FrameOutcome::SubmittedPresentationSkipped);
            auto discarded = image();
            discarded.workload.renderer = 99;
            capture.readback(discarded);
            require(!capture.failed() && !fs::exists(output / (std::string(names[stop]) + ".ppm")),
                    "discarded first/later generations neither pin nor poison accepted identity");
            capture.advance();
        }
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        require(capture.beginCapture(), "consistent generation retry admits normally");
        capture.noteDrawTime(2, 2);
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        auto accepted = image();
        accepted.workload.renderer = 19;
        capture.readback(accepted);
        auto duplicate = image();
        duplicate.workload.renderer = 100;
        capture.readback(duplicate);
        require(!capture.failed(), "stale duplicate callback cannot invalidate an accepted image");
        capture.advance();
    }
    require(capture.complete() && !capture.failed(), "consistent non-default renderer completes after discarded generations");
    const auto manifest = read(output / "tour.tsv");
    for (const auto* name : names)
        require(manifest.find(std::string(name) + "\t" + name + ".ppm\t19\t") != std::string::npos,
                "only the accepted renderer generation appears in each completed view");
    requireDiscarded(manifest, "front", 1);
    requireDiscarded(manifest, "garden", 1);
}

void renderLabelAdmission(Fixture& fixture) {
    using Path = mgfx::PresentationPath;
    constexpr std::array<void (*)(vk::GpuTimingWorkload&), 9> invalidLabels{
        [](auto& w) { w.views = 0; }, [](auto& w) { w.views = 3; },
        [](auto& w) { w.views = std::numeric_limits<std::uint32_t>::max(); },
        [](auto& w) { w.renderRecipe.presentation.samples = 0; },
        [](auto& w) { w.renderRecipe.presentation.samples = 3; },
        [](auto& w) { w.renderRecipe.presentation.samples = 16; },
        [](auto& w) { w.renderRecipe.presentation.samples = std::numeric_limits<std::uint32_t>::max(); },
        [](auto& w) { w.renderRecipe.presentation.path = static_cast<Path>(2); },
        [](auto& w) { w.renderRecipe.presentation.path = static_cast<Path>(255); }};
    unsigned run = 0;
    for (const auto edit : invalidLabels) {
        for (unsigned rejectedStop : {0u, 3u}) {
            const auto output = fixture.path / ("invalid-label-" + std::to_string(run++));
            InspectionTourCapture capture(output, content, 1, 0, -2);
            for (unsigned stop = 0; stop < rejectedStop; ++stop) {
                capture.observe(vk::FrameOutcome::SubmittedPresented);
                require(capture.beginCapture(), "render-label fixture admits its valid prefix");
                capture.noteDrawTime(1, 1);
                capture.observe(vk::FrameOutcome::SubmittedPresented);
                capture.readback(image());
                capture.advance();
            }
            const auto path = output / (std::string(capture.label()) + ".ppm");
            const auto pending = path.string() + ".pending";
            { std::ofstream marker(pending); marker << "labels must admit before IO"; }
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            require(capture.beginCapture(), "invalid-label view reaches the admission boundary");
            capture.noteDrawTime(2, 2);
            capture.observe(vk::FrameOutcome::SubmittedPresented);
            auto invalid = image();
            edit(invalid.workload);
            capture.readback(invalid);
            require(capture.failed() && std::string(capture.error()).find("render labels") != std::string::npos,
                    "unsupported view/sample/path labels fail immediately");
            capture.readback(image()); capture.advance();
            require(capture.failed() && !capture.complete() && !fs::exists(path) &&
                        read(pending) == "labels must admit before IO" && !fs::exists(output / "tour.tsv"),
                    "invalid render labels cannot open image output or complete a tour");
            for (unsigned stop = 0; stop < rejectedStop; ++stop) {
                const auto name = InspectionViewControl(InspectionTour::views[stop]).label();
                require(read(output / (std::string(name) + ".ppm")) == "P6\n2 1\n255\n" +
                            std::string("\1\2\3\5\6\7", 6), "label rejection preserves prior accepted images");
            }
        }
    }
    // Real representable path/sample combinations, with both mono and stereo
    // labels. Quality remains opaque; UINT32_MAX must not become an admission error.
    for (auto path : {Path::HdrComposite, Path::DirectForward}) {
        for (auto samples : {1u, 2u, 4u, 8u}) {
            if (path == Path::HdrComposite && samples != 1) continue;
            for (auto views : {1u, 2u}) {
                const auto output = fixture.path / ("valid-label-" + std::to_string(run++));
                InspectionTourCapture capture(output, content, 1, 0, -2);
                for (unsigned stop = 0; stop < 4; ++stop) {
                    capture.observe(vk::FrameOutcome::SubmittedPresented);
                    require(capture.beginCapture(), "supported render labels admit a settled view");
                    capture.noteDrawTime(1, 1);
                    auto frame = image();
                    frame.workload.views = views;
                    frame.workload.qualityTier = std::numeric_limits<std::uint32_t>::max();
                    frame.workload.renderRecipe.presentation.path = path;
                    frame.workload.renderRecipe.presentation.samples = samples;
                    if (stop == 0) {
                        // Discarded pixels never reach publication admission.
                        auto discard = frame;
                        for (const auto edit : invalidLabels) edit(discard.workload);
                        capture.observe(vk::FrameOutcome::SubmittedPresentationSkipped);
                        capture.readback(discard);
                        require(!capture.failed(), "discarded unsupported labels cannot poison a valid retry");
                        capture.advance();
                        capture.observe(vk::FrameOutcome::SubmittedPresented);
                        require(capture.beginCapture(), "supported retry admits after discarded invalid labels");
                        capture.noteDrawTime(1, 1);
                    }
                    capture.observe(vk::FrameOutcome::SubmittedPresented);
                    capture.readback(frame);
                    auto duplicate = frame;
                    duplicate.workload.views = 0;
                    capture.readback(duplicate);
                    require(!capture.failed(), "accepted image ignores a duplicate with invalid labels");
                    capture.advance();
                }
                require(capture.complete() && !capture.failed() &&
                            read(output / "tour.tsv").find("\t4294967295\t" + std::to_string(views) + "\t") != std::string::npos,
                        "supported mono/stereo path/sample evidence and opaque quality label publish");
            }
        }
    }
}

void exclusiveCapturePublication(Fixture& fixture) {
    // Collisions arrive after the owner has admitted a new output directory.
    // Ordinary files and symlinks must survive at both staging/final names.
    for (bool manifest : {false, true}) {
        for (bool pending : {false, true}) {
            for (bool link : {false, true}) {
                const auto output = fixture.path / (std::string("exclusive-") +
                    (manifest ? "manifest-" : "image-") + (pending ? "pending-" : "final-") +
                    (link ? "link" : "file"));
                InspectionTourCapture capture(output, content, 1, 0, -2);
                const auto collision = output / (manifest ? (pending ? "tour.pending.tsv" : "tour.tsv") :
                                                              (pending ? "front.ppm.pending" : "front.ppm"));
                const auto evidence = output / "keep.txt";
                { std::ofstream marker(evidence, std::ios::binary); marker << "prior evidence"; }
                if (link) fs::create_symlink(evidence.filename(), collision);
                else { std::ofstream marker(collision, std::ios::binary); marker << "prior artifact"; }
                const auto collisionBytes = read(collision);
                const unsigned stops = manifest ? 4 : 1;
                for (unsigned stop = 0; stop < stops; ++stop) {
                    capture.observe(vk::FrameOutcome::SubmittedPresented);
                    require(capture.beginCapture(), "publication collision reaches its intended readback");
                    capture.noteDrawTime(1 + stop, 1 + stop);
                    capture.observe(vk::FrameOutcome::SubmittedPresented);
                    capture.readback(image());
                    capture.advance();
                }
                require(capture.failed() && !capture.complete(), "existing staging/final artifact rejects publication");
                require(read(collision) == collisionBytes && fs::is_symlink(collision) == link &&
                            read(evidence) == "prior evidence", "collision preserves prior artifact, link and evidence bytes");
                const auto staging = output / (manifest ? "tour.pending.tsv" : "front.ppm.pending");
                if (!pending) require(!fs::exists(staging), "failed final publication cleans only its own staging file");
                if (!manifest) require(!fs::exists(output / "tour.tsv"), "failed image cannot publish a completed manifest");
                if (pending) require(!fs::exists(output / (manifest ? "tour.tsv" : "front.ppm")),
                                     "staging collision cannot publish a final artifact");
                if (manifest) {
                    for (const auto* name : {"front", "garden", "ceiling", "floor"})
                        require(read(output / (std::string(name) + ".ppm")) ==
                                    "P6\n2 1\n255\n" + std::string("\1\2\3\5\6\7", 6),
                                "manifest rejection preserves all previously published images");
                }
                // A later callback/advance cannot silently retry after failure.
                fs::remove(collision);
                capture.readback(image());
                capture.advance();
                require(!fs::exists(collision) && capture.failed() && !capture.complete(),
                        "publication collision stays terminal after the blocker is removed");
            }
        }
    }
}

void failuresContract(Fixture& fixture) {
    for (unsigned mode = 0; mode < 10; ++mode) {
        const auto output = fixture.path / ("failed-" + std::to_string(mode));
        InspectionTourCapture capture(output, content, 1, 0, -2);
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        require(capture.beginCapture(), "failure fixture admits request");
        capture.noteDrawTime(1, 1);
        auto result = image();
        if (mode == 0) result.status = vk::CaptureStatus::Cancelled;
        if (mode == 1) result.submitted = false;
        if (mode == 2) capture.noteDrawTime(std::numeric_limits<double>::quiet_NaN(), 0);
        if (mode == 3) result.image.pixels = nullptr;
        if (mode == 4) result.workload.renderRecipe.outputColorFormat = 0;
        if (mode == 5) fs::create_directory(output / "front.ppm");
        if (mode == 6) result.workload.renderRecipe.known = false;
        if (mode == 7) result.image.width = 8193;
        if (mode == 8) {
            result.image.format = VK_FORMAT_D32_SFLOAT;
            result.workload.renderRecipe.outputColorFormat = static_cast<std::uint32_t>(result.image.format);
        }
        if (mode == 9) capture.noteDrawTime(1, std::numeric_limits<float>::quiet_NaN());
        capture.readback(result);
        capture.advance();
        require(capture.failed() && !capture.complete() && !fs::exists(output / "tour.tsv"),
                "cancel/invalid/readback/publication failure cannot complete a bundle");
    }
    const auto output = fixture.path / "manifest failure";
    InspectionTourCapture capture(output, content, 1, 0, -2);
    fs::create_directory(output / "tour.tsv");
    for (unsigned i = 0; i < 4; ++i) {
        capture.observe(vk::FrameOutcome::SubmittedPresented);
        require(capture.beginCapture(), "manifest failure fixture admits capture");
        capture.noteDrawTime(1, 1); capture.readback(image()); capture.advance();
    }
    require(capture.failed() && !capture.complete(), "manifest failure is terminal, not schedule completion");
    fs::remove(output / "tour.tsv");
    capture.advance();
    require(!fs::exists(output / "tour.tsv"), "failed publication is not silently retried");
}
} // namespace

int main(int argc, char** argv) {
    try {
        Fixture fixture;
        exclusiveCapturePublication(fixture);
        preparedCameraRejection(fixture);
        schedule(); consecutiveSettling(); bundle(fixture);
        interruptedReadbacks(fixture); interruptedTerminalReadbacks(fixture);
        interruptedFinalRetirement(fixture); repeatedDiscardProvenance(fixture); failuresContract(fixture);
        imageBytePlanning(); imageBudgetPublication(fixture);
        rendererGenerationPublication(fixture);
        renderLabelAdmission(fixture);
        // Optional tiny artifact for a real C++ writer -> Python reader check.
        // Normal contract runs keep their existing disposable-fixture behavior.
        if (argc == 2 && failures == 0) {
            if (!fs::create_directory(argv[1])) throw std::runtime_error("export directory already exists");
            fs::copy(fixture.path / "complete bundle", argv[1], fs::copy_options::recursive);
        }
    }
    catch (const std::exception& error) { require(false, error.what()); }
    std::cout << "Inspection tour: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
