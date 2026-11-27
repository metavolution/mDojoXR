#include "app/AppOptions.h"
#include "app/AudioEngineConfigResolver.h"
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
void require(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}
mdojo::AppOptions parse(std::initializer_list<const char*> args) {
    std::vector<char*> argv;
    for (auto arg : args) argv.push_back(const_cast<char*>(arg));
    return mdojo::parseOptions(static_cast<int>(argv.size()), argv.data());
}
template<class F> void rejects(F f) {
    try { f(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid quiet protocol admitted");
}
}
int main() try {
    using namespace mdojo;
    const auto manual = parse({"app"});
    require(!quietDesktopTest(manual) && manual.maxFrames == 0 && !manual.mute,
            "manual launch policy changed");
    for (auto flag : {"--max-frames=24", "--screenshot=12", "--resize-smoke=6", "--session-seconds=1"}) {
        const auto automatic = parse({"app", flag});
        require(quietDesktopTest(automatic) && automatic.mute &&
                !resolveAudioEngineConfig(automatic).playbackEnabled,
                "automated run did not select quiet muted policy");
        require(automatic.maxFrames > 0 || automatic.sessionSeconds > 0,
                "quiet run was unbounded");
    }
    const auto explicitQuiet = parse({"app", "--test-window=quiet", "--replay-once"});
    require(quietDesktopTest(explicitQuiet) && explicitQuiet.maxFrames == 120,
            "replay-once without a replay bypassed finite quiet default");
    const auto lateCapture = parse({"app", "--screenshot=250"});
    const auto replay = parse({"app", "--replay=fixture.mdojoxr", "--replay-once"});
    require(quietDesktopTest(replay) && replay.mute && replay.maxFrames == 0,
            "bounded replay did not select quiet policy or lost EOF termination");
    require(lateCapture.maxFrames == 258, "automatic bound precedes requested capture");
    for (const auto args : {
            std::initializer_list<const char*>{"app", "--test-window=visible", "--max-frames=24"},
            std::initializer_list<const char*>{"app", "--max-frames=24", "--test-window=visible"}}) {
        const auto visible = parse(args);
        require(!quietDesktopTest(visible) && !visible.mute && visible.maxFrames == 24,
                "explicit visible policy lost to CLI ordering");
    }
    rejects([] { (void)parse({"app", "--test-window=wrong"}); });
    rejects([] { (void)parse({"app", "--test-window=quiet", "--xr"}); });
    rejects([] { (void)parse({"app", "--screenshot=2147483647"}); });
    const auto timed=parse({"app","--scenario=basic","--test-duration-seconds=7",
        "--test-capture-after-seconds=5","--screenshot-path=timed.ppm"});
    require(timed.testDurationSeconds==7 && timed.testCaptureAfterSeconds==5 &&
            timed.basicGame && timed.desktopSequence==DesktopSequenceMode::Off &&
            quietDesktopTest(timed) && timed.mute && timed.maxFrames==0 && timed.sessionSeconds==0,
            "timed test did not retain its wall-only bound and quiet policy");
    const auto visibleTimed=parse({"app","--test-window=visible","--basic-game",
        "--test-duration-seconds=60","--test-capture-after-seconds=1","--screenshot-path=timed.ppm"});
    require(!quietDesktopTest(visibleTimed) && visibleTimed.mute && visibleTimed.maxFrames==0 &&
            visibleTimed.testDurationSeconds==60 && visibleTimed.testCaptureAfterSeconds==1,
            "visible timed mode changed its explicit window or wall limit");
    require(!desktopLiveInputEnabled(timed) && !desktopLiveInputEnabled(visibleTimed) &&
            desktopLiveInputEnabled(manual), "default live input policy changed");
    const auto playable = parse({"app", "--basic-game", "--test-window=playable",
        "--test-duration-seconds=10", "--test-capture-after-seconds=7", "--screenshot-path=play.ppm"});
    require(!quietDesktopTest(playable) && desktopLiveInputEnabled(playable) && playable.mute &&
            playable.testDurationSeconds == 10 && playable.testCaptureAfterSeconds == 7,
            "playable tour lost live controls or bounded capture policy");
    require(timed.testView == DesktopInspectionView::Front, "default player view changed");
    const auto gallery = parse({"app", "--desktop-sequence=gallery-hover",
        "--test-duration-seconds=7", "--test-capture-after-seconds=5", "--screenshot-path=x"});
    require(gallery.basicGame && gallery.desktopSequence == DesktopSequenceMode::GalleryHover &&
            gallery.testDurationSeconds == 7 && gallery.testCaptureAfterSeconds == 5,
            "timed gallery hover was not selected");
    for (const auto flag : {"--test-view=front", "--test-view=oblique-left",
                            "--test-view=oblique-right", "--test-view=near", "--test-view=birdseye"}) {
        const auto inspected = parse({"app", "--scenario=basic", "--test-window=visible",
            "--test-duration-seconds=7", "--test-capture-after-seconds=5",
            "--screenshot-path=inspection.ppm", flag});
        require(inspected.basicGame && inspected.mute && inspected.maxFrames == 0 &&
                inspected.desktopSequence == DesktopSequenceMode::Off,
                "inspection changed session mode or bounded silent policy");
    }
    require(parse({"app", "--scenario=basic", "--test-duration-seconds=7",
        "--test-capture-after-seconds=5", "--screenshot-path=x", "--test-view=near"}).testView ==
            DesktopInspectionView::Near, "near selector not propagated");
    require(parse({"app", "--scenario=basic", "--test-duration-seconds=7",
        "--test-capture-after-seconds=5", "--screenshot-path=x", "--test-view=birdseye"}).testView ==
            DesktopInspectionView::Birdseye, "birdseye selector not propagated");
    for (const auto args : {
        std::initializer_list<const char*>{"app", "--test-view=front"},
        {"app", "--scenario=basic", "--test-view=near", "--max-frames=120"},
        {"app", "--scenario=basic", "--test-duration-seconds=7", "--test-capture-after-seconds=5", "--screenshot-path=x", "--test-view"},
        {"app", "--scenario=basic", "--test-duration-seconds=7", "--test-capture-after-seconds=5", "--screenshot-path=x", "--test-view=unknown"},
        {"app", "--test-view=birdseye"},
        {"app", "--xr", "--scenario=basic", "--test-duration-seconds=7", "--test-capture-after-seconds=5", "--screenshot-path=x", "--test-view=birdseye"},
        {"app", "--xr", "--scenario=basic", "--test-duration-seconds=7", "--test-capture-after-seconds=5", "--screenshot-path=x", "--test-view=near"},
        {"app", "--scenario=basic", "--test-duration-seconds=7", "--test-capture-after-seconds=5", "--screenshot-path=x", "--test-view=near", "--replay=x"}})
        rejects([&] { (void)parse(args); });
    for(const auto args:{
        std::initializer_list<const char*>{"app","--basic-game","--test-duration-seconds=7","--screenshot-path=x"},
        {"app","--basic-game","--test-capture-after-seconds=5","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path="},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=7","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=0","--test-capture-after-seconds=1","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=61","--test-capture-after-seconds=1","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=7x","--test-capture-after-seconds=1","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds","--test-capture-after-seconds=1","--screenshot-path=x"},
        {"app","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--max-frames=0"},
        {"app","--session-seconds=0","--scenario=basic","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--screenshot=0"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--resize-smoke=0"},
        {"app","--xr","--scenario=basic","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--replay="},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--replay-once"},
        {"app","--mock-controller-dropout","--scenario=basic","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x"},
        {"app","--desktop-sequence=benchmark","--scenario=basic","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--basic-score-goal=0"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--basic-research-exercise=melee"},
        {"app","--basic-game","--test-duration-seconds=7","--test-capture-after-seconds=5","--screenshot-path=x","--wellness"}})
        rejects([&]{(void)parse(args);});
    AppOptions direct;
    direct.testWindowMode = DesktopTestWindowMode::Quiet;
    resolveDesktopTestOptions(direct);
    resolveDesktopTestOptions(direct);
    require(direct.mute && direct.maxFrames == 120, "direct/idempotent quiet resolution failed");
    std::puts("desktop quiet testing contract passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
