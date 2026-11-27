#include "mgfx/vk/CaptureLifecycle.h"
#include "DielectricCapture.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <iterator>

using namespace mgfx::vk;
using namespace epi_sculpt;
#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << "check failed at " << __LINE__ << ": " #expr "\n"; std::abort(); \
} } while (false)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::filesystem::path root(argv[1]);
    const std::array<std::uint8_t, 4> pixel{255, 0, 0, 255};
    const CaptureResult image{1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr};
    constexpr auto usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    // Submit two real writer callbacks, close before normal slot reuse. The
    // same production finalization gate must retire before reading either slot.
    {
        CaptureLifecycle captures(3);
        bool ownersAlive = true, retired = false;
        int waits = 0, reads = 0, completed = 0, cancelled = 0;
        std::vector<std::filesystem::path> pairs;
        ImplicitFrameRequest current{};
        current.width = 640; current.height = 360;
        current.frame.time = 7.25f;
        current.cameraPosition = {2, 1, 5, 0};
        for (std::size_t slot = 0; slot < 2; ++slot) {
            current.frame.generation = static_cast<std::uint32_t>(42 + slot);
            CHECK(captures.request([&, state = current](const CaptureOutcome& out) {
                CHECK(ownersAlive && retired);
                CHECK(out.status == CaptureStatus::Completed && out.submitted);
                CHECK(out.image.width == 1 && out.image.height == 1);
                CHECK(out.image.format == image.format);
                CHECK(captures.request([](const auto&) {}) == CaptureAdmission::Closed);
                pairs.push_back(writeDielectricCapture(root, state, 40,
                    out.image.width, out.image.height, {out.image.pixels, 4}, false));
                ++completed;
            }) == CaptureAdmission::Accepted);
            CHECK(captures.prepareReadback(slot, image, usage, false) == 4);
            captures.markSubmitted(slot);
        }
        const auto cancelledRequest = [&](const CaptureOutcome& out) {
            CHECK(ownersAlive && retired);
            CHECK(out.status == CaptureStatus::Cancelled && !out.submitted && !out.image.pixels);
            ++cancelled;
        };
        CHECK(captures.request(cancelledRequest) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(2, image, usage, false) == 4); // never submitted
        CHECK(captures.request(cancelledRequest) == CaptureAdmission::Accepted); // still queued
        current.frame.generation = 99; current.frame.time = 99;
        current.cameraPosition = {99, 99, 99, 0};
        const auto wait = [&] { ++waits; retired = true; return VK_SUCCESS; };
        const auto read = [&](std::size_t slot) {
            CHECK(retired && ownersAlive && slot < 2); ++reads; return pixel.data();
        };
        CHECK(captures.finishAfterRetirement(wait, read) == VK_SUCCESS);
        CHECK(captures.finishAfterRetirement(wait, read) == VK_SUCCESS);
        captures.stop();
        CHECK(waits == 1 && reads == 2 && completed == 2 && cancelled == 2);
        CHECK(pairs.size() == 2 && pairs[0] != pairs[1]);
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            std::ifstream json(pairs[i] / "state.json");
            const std::string state{std::istreambuf_iterator<char>(json), {}};
            CHECK(state.find("\"generation\": " + std::to_string(42 + i)) != std::string::npos);
            CHECK(state.find("\"simulation_time\": 7.25") != std::string::npos);
            CHECK(state.find("\"camera_eye\": [2, 1, 5]") != std::string::npos);
            CHECK(state.find("\"field_extent\": [640, 360]") != std::string::npos);
            CHECK(state.find("\"png_extent\": [1, 1]") != std::string::npos);
            std::ifstream png(pairs[i] / "frame.png", std::ios::binary);
            std::array<unsigned char, 24> header{};
            png.read(reinterpret_cast<char*>(header.data()), header.size());
            CHECK(png.gcount() == 24);
            CHECK(header[0] == 137 && header[1] == 'P' && header[2] == 'N' && header[3] == 'G');
            CHECK(header[16] == 0 && header[17] == 0 && header[18] == 0 && header[19] == 1);
            CHECK(header[20] == 0 && header[21] == 0 && header[22] == 0 && header[23] == 1);
        }
        ownersAlive = false; // No callback remains for owner/buffer teardown.
        CHECK(captures.finishAfterRetirement(wait, read) == VK_SUCCESS);
        CHECK(waits == 1 && reads == 2);
    }

    // A returned retirement failure must never call the pixel reader/writer,
    // and repeated finalization must preserve that failure rather than retry.
    {
        CaptureLifecycle captures(1);
        int waits = 0, reads = 0, failures = 0;
        CHECK(captures.request([&](const CaptureOutcome& out) {
            CHECK(out.status == CaptureStatus::Failed && out.submitted && !out.image.pixels);
            ++failures;
        }) == CaptureAdmission::Accepted);
        CHECK(captures.prepareReadback(0, image, usage, false) == 4);
        captures.markSubmitted(0);
        const auto wait = [&] { ++waits; return VK_ERROR_DEVICE_LOST; };
        const auto read = [&](std::size_t) { ++reads; return pixel.data(); };
        CHECK(captures.finishAfterRetirement(wait, read) == VK_ERROR_DEVICE_LOST);
        CHECK(captures.finishAfterRetirement(wait, read) == VK_ERROR_DEVICE_LOST);
        CHECK(waits == 1 && reads == 0 && failures == 1);
    }

    // Prior normal delivery is not repeated on close. Unavailable host pixels
    // fail only their request; later slots still complete.
    {
        CaptureLifecycle captures(3);
        int successes = 0, failures = 0, reads = 0;
        for (std::size_t slot = 0; slot < 3; ++slot) {
            CHECK(captures.request([&](const CaptureOutcome& out) {
                if (out.status == CaptureStatus::Completed) ++successes;
                else { CHECK(out.status == CaptureStatus::Failed); ++failures; }
            }) == CaptureAdmission::Accepted);
            CHECK(captures.prepareReadback(slot, image, usage, false) == 4);
            captures.markSubmitted(slot);
        }
        captures.complete(0, pixel.data());
        CHECK(captures.finishAfterRetirement([] { return VK_SUCCESS; },
            [&](std::size_t slot) -> const std::uint8_t* {
                CHECK(slot != 0); ++reads;
                if (slot == 1) throw std::runtime_error("injected map failure");
                return pixel.data();
            }) == VK_SUCCESS);
        CHECK(reads == 2 && successes == 2 && failures == 1);
    }
    std::cout << "capture shutdown checks passed\n";
}
