#include "DielectricCaptureController.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <iterator>

using namespace epi_sculpt;
using namespace mgfx::vk;
#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << "check failed at " << __LINE__ << ": " #expr "\n"; std::abort(); \
} } while (false)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::filesystem::path root(argv[1]);
    const auto initialPairs = std::filesystem::exists(root)
        ? std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator{}) : 0;
    std::vector<DielectricCaptureReport> reports;
    const auto reporter = [&](const DielectricCaptureReport& r) { reports.push_back(r); };
    ImplicitFrameRequest state{};
    state.width = 640; state.height = 360;
    state.frame.generation = 42; state.frame.time = 7.25f;
    state.cameraPosition = {2, 1, 5, 0};
    CaptureLifecycle lifecycle(2);
    int admissions = 0;
    const auto submit = [&](CaptureOutcomeFn callback) {
        ++admissions; return lifecycle.request(std::move(callback));
    };
    {
        DielectricCaptureController controller(root, 40, reporter);
        controller.select(state, false, submit);
        CHECK(admissions == 0);
        controller.request(); controller.request();
        controller.select(std::nullopt, false, submit);
        CHECK(controller.pending() && admissions == 0 && reports.empty());
        controller.select(state, false, submit);
        CHECK(!controller.pending() && admissions == 1 && reports.empty());
        CHECK(lifecycle.prepareReadback(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr},
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false) == 4);
        lifecycle.markSubmitted(0);
        state.frame.generation = 43;
        controller.request(); controller.select(state, false, submit);
        CHECK(lifecycle.prepareReadback(1, {1, 1, VK_FORMAT_B8G8R8A8_UNORM, nullptr},
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false) == 4);
        lifecycle.markSubmitted(1);
    } // Delayed callbacks must not access this destroyed controller.
    state.frame.generation = 99; state.frame.time = 99;
    state.cameraPosition = {99, 99, 99, 0};
    const std::array<std::uint8_t, 4> rgba{255, 0, 0, 255}, bgra{0, 0, 255, 255};
    int reads = 0;
    CHECK(lifecycle.finishAfterRetirement([] { return VK_SUCCESS; },
        [&](std::size_t slot) { ++reads; return slot == 0 ? rgba.data() : bgra.data(); }) == VK_SUCCESS);
    CHECK(reads == 2 && reports.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(reports[i].status == DielectricCaptureStatus::Saved);
        CHECK(std::filesystem::exists(reports[i].directory / "frame.png"));
        std::ifstream in(reports[i].directory / "state.json");
        const std::string json{std::istreambuf_iterator<char>(in), {}};
        CHECK(json.find("\"generation\": " + std::to_string(42 + i)) != std::string::npos);
        CHECK(json.find("\"camera_eye\": [2, 1, 5]") != std::string::npos);
        CHECK(json.find("\"simulation_time\": 7.25") != std::string::npos);
        CHECK(json.find("\"ray_steps\": 40") != std::string::npos);
    }
    CHECK(rgba[0] == 255 && bgra[0] == 0); // Borrowed source pixels are never changed.

    DielectricCaptureController controller(root, 40, reporter);
    const auto noSubmit = [](CaptureOutcomeFn) -> CaptureAdmission { std::abort(); };
    controller.request(); controller.select(state, true, noSubmit);
    CHECK(!controller.pending() && reports.back().status == DielectricCaptureStatus::Cancelled);
    const auto n = reports.size(); controller.cancelPending(); CHECK(reports.size() == n);
    controller.request(); controller.cancelPending();
    CHECK(reports.size() == n + 1 && reports.back().status == DielectricCaptureStatus::Cancelled);
    for (auto admission : {CaptureAdmission::Busy, CaptureAdmission::Closed, CaptureAdmission::Invalid}) {
        controller.request();
        controller.select(state, false, [=](CaptureOutcomeFn) { return admission; });
        CHECK(!controller.pending() && reports.back().status == DielectricCaptureStatus::Rejected);
    }
    controller.request();
    controller.select(state, false, [](CaptureOutcomeFn) -> CaptureAdmission {
        throw std::runtime_error("injected submission failure");
    });
    CHECK(reports.back().status == DielectricCaptureStatus::Failed);

    // Reporter/writer errors cannot escape the production callback or turn a
    // failed readback into a filesystem write. No extra file pairs are created.
    const auto deliver = [&](DielectricCaptureController& c, CaptureOutcome outcome) {
        CaptureOutcomeFn callback;
        c.request(); c.select(state, false, [&](CaptureOutcomeFn fn) {
            callback = std::move(fn); return CaptureAdmission::Accepted;
        });
        CHECK(bool(callback)); callback(outcome);
    };
    deliver(controller, {CaptureStatus::Failed, true, {}});
    CHECK(reports.back().status == DielectricCaptureStatus::Failed);
    deliver(controller, {CaptureStatus::Cancelled, true, {}});
    CHECK(reports.back().status == DielectricCaptureStatus::Cancelled);
    deliver(controller, {CaptureStatus::Completed, true, {1, 1, VK_FORMAT_UNDEFINED, rgba.data()}});
    CHECK(reports.back().status == DielectricCaptureStatus::Failed);
    DielectricCaptureController blocked(reports[0].directory / "state.json", 40, reporter);
    deliver(blocked, {CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, rgba.data()}});
    CHECK(reports.back().status == DielectricCaptureStatus::Failed);
    DielectricCaptureController throwing(root, 40, [](const auto&) { throw std::runtime_error("reporter"); });
    deliver(throwing, {CaptureStatus::Cancelled, false, {}});
    CHECK(std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator{}) == initialPairs + 2);
    std::cout << "dielectric capture controller checks passed\n";
}
