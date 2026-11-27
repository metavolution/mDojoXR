#include "DielectricCapture.h"
#include <cassert>
#include <iostream>

using namespace epi_sculpt;

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::filesystem::path root(argv[1]);
    SculptureProgramParams params{};
    params.seedAlpha = 0.75f;
    params.feedbackIterations = 6;
    ImplicitCamera camera{};
    camera.position = {2.0f, 1.0f, 5.0f};
    ImplicitFrameRequest current{};
    std::string error;
    assert(makeImplicitFrameRequest(params, 7.25f, 0, 0, 42, 640, 360, camera, current, error));
    const auto captured = current; // Same immutable value capture used by the launcher.
    current.frame.time = 99;
    current.cameraPosition[0] = 90;
    current.frame.generation = 43;
    const std::array<std::uint8_t, 8> bgra{0, 0, 255, 255, 255, 0, 0, 128};
    const std::vector<std::uint8_t> expected{255, 0, 0, 255, 0, 0, 255, 128};
    assert(dielectricCaptureRgba(bgra, true) == expected);
    assert(dielectricCaptureRgba(expected, false) == expected);
    const auto a = writeDielectricCapture(root, captured, 40, 2, 1, bgra, true);
    const auto b = writeDielectricCapture(root, captured, 40, 2, 1, expected, false);
    assert(a != b);
    for (const auto& dir : {a, b}) {
        assert(std::filesystem::exists(dir / "frame.png"));
        assert(std::filesystem::exists(dir / "state.json"));
        assert(!std::filesystem::exists(dir / "state.json.tmp"));
    }
    bool rejected = false;
    try { (void)writeDielectricCapture(root, captured, 40, 3, 1, bgra, true); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    auto invalid = captured;
    invalid.frame.time = std::numeric_limits<float>::quiet_NaN();
    rejected = false;
    try { (void)writeDielectricCapture(root, invalid, 40, 2, 1, bgra, true); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    // Filesystem failures are reported rather than overwriting an existing file.
    rejected = false;
    try { (void)writeDielectricCapture(a / "state.json", captured, 40, 2, 1, bgra, true); }
    catch (const std::filesystem::filesystem_error&) { rejected = true; }
    assert(rejected && std::filesystem::exists(a / "state.json"));
    std::cout << a.string() << '\n' << b.string() << '\n';
}
