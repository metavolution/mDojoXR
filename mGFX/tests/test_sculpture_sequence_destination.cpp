#include "../../3dEpiSculpTMorph/SculptureSequenceDestination.h"
#include "../../3dEpiSculpTMorph/SculptureCaptureAdmission.h"
#include "../../3dEpiSculpTMorph/SculptureStateRecorder.h"
#include <array>
#include <cassert>
#include <functional>
#include <set>
#include <thread>
using namespace epi_sculpt;
namespace fs = std::filesystem;
int main(int argc, char** argv) {
    assert(argc == 2);
    auto runRoot = SculptureSequenceDestination::reserve(argv[1], "test-run");
    assert(runRoot);
    const fs::path root = *runRoot;
    assert(!SculptureSequenceDestination::reserve(root, "../escape"));
    fs::create_directories(root / "collision-0");
    auto collision = SculptureSequenceDestination::reserve(root, "collision");
    assert(collision && fs::path(*collision).filename() == "collision-1");
    std::array<std::optional<std::string>, 8> paths;
    std::array<std::thread, 8> threads;
    for (unsigned i=0; i<8; ++i) threads[i] = std::thread([&,i] { paths[i] = SculptureSequenceDestination::reserve(root, "parallel"); });
    for (auto& t : threads) t.join();
    std::set<std::string> unique;
    for (auto& path : paths) { assert(path); unique.insert(*path); }
    assert(unique.size() == 8);
    for(unsigned i=0;i<128;++i) fs::create_directory(root / ("full-" + std::to_string(i)));
    assert(!SculptureSequenceDestination::reserve(root,"full"));

    SculptureCaptureAdmission intent;
    SculptureSequenceDestination destination;
    std::vector<std::function<void()>> callbacks;
    std::vector<std::string> savedPaths;
    bool busy = true;
    fs::path base = root / "blocked";
    { std::ofstream out(base); out << "file, not directory"; }
    const std::array<std::uint8_t,4> bgra{7,20,250,123};
    mgfx::vk::CaptureResult pixels{1,1,VK_FORMAT_B8G8R8A8_UNORM,bgra.data()};
    std::uint64_t sessionA = 0, observed = 0;
    auto submit = [&](auto request) {
        observed = request.sequenceSession;
        auto directory = destination.directoryFor(request.sequenceSession, base);
        if (!directory || busy) return mgfx::vk::CaptureAdmission::Busy;
        savedPaths.push_back(*directory);
        callbacks.push_back([directory = *directory, index = request.sequenceIndex, pixels] {
            assert(SculptureStateRecorder::captureSequenceFrame(pixels, index, directory));
        });
        return mgfx::vk::CaptureAdmission::Accepted;
    };
    const EventSequenceRecorderControl start{EventSequenceRecorderControl::Action::Start};
    const EventSequenceRecorderControl stop{EventSequenceRecorderControl::Action::Stop};
    intent.onEvent(start);
    assert(intent.admit(submit) == mgfx::vk::CaptureAdmission::Busy);
    assert(intent.nextSequenceIndex() == 0 && callbacks.empty());
    sessionA = observed;
    fs::remove(base); fs::create_directory(base);
    intent.admit(submit);
    auto pending = destination.directoryFor(sessionA,base);
    intent.onEvent(start); busy = false;
    assert(intent.admit(submit) == mgfx::vk::CaptureAdmission::Accepted);
    assert(observed == sessionA && savedPaths[0] == *pending);
    intent.onEvent(stop); intent.onEvent(start);
    intent.admit(submit);
    assert(observed != sessionA && savedPaths[0] != savedPaths[1]);
    callbacks[1](); // New session completes first.
    callbacks[0](); // Old callback must retain its original destination.
    auto read = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto oldFile = fs::path(savedPaths[0]) / "frame_00000.png";
    const auto oldBytes = read(oldFile); assert(!oldBytes.empty());
    intent.onEvent(stop); intent.onEvent(start); intent.admit(submit); callbacks[2]();
    assert(read(oldFile) == oldBytes);
    fs::path longRoot = root;
    for(unsigned i=0;i<8;++i) longRoot /= std::string(40,'a');
    auto longDirectory = SculptureSequenceDestination::reserve(longRoot,"long");
    assert(longDirectory && longDirectory->size()>256);
    assert(SculptureStateRecorder::captureSequenceFrame(pixels,0,*longDirectory));
    assert(fs::exists(fs::path(*longDirectory)/"frame_00000.png"));
    const auto failure = root / "writer-failure";
    fs::create_directories(failure / "frame_00000.png");
    assert(!SculptureStateRecorder::captureSequenceFrame(pixels,0,failure.string()));
    auto invalid=pixels; invalid.width=0;
    assert(!SculptureStateRecorder::captureSequenceFrame(invalid,0,root.string()));
}
