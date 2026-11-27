#include "DielectricReplay.h"
#include "DielectricCapture.h"
#include <cassert>
#include <iostream>

using namespace epi_sculpt;

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::filesystem::path path(argv[1]);
    SculptureProgramParams params{};
    params.pre = {2.0f, .05f, .001f, .3f};
    params.feedbackIterations = 8;
    params.seedWidth = .25f;
    params.seedAlpha = 8;
    params.patternSpeed = .5f;
    params.seedPulseFrequency = 40;
    params.seedPulseAmplitude = 2;
    params.hueRotation = 1;
    params.worldScale = .1f;
    ImplicitCamera camera{};
    camera.position = {2, 1, 5};
    camera.fovYRadians = 1.04719755f;
    ImplicitFrameRequest captured{};
    std::string diagnostic;
    assert(makeImplicitFrameRequest(params, 7.25f, 0, 0, 42, 640, 360, camera, captured, diagnostic));
    auto json = nlohmann::json::parse(dielectricCaptureJson(captured, 80, 1280, 720));
    const auto save = [&](const auto& value) { std::ofstream out(path); out << value.dump(); };
    save(json);
    const auto replay = loadDielectricReplay(path);
    ImplicitFrameRequest restored{};
    assert(makeImplicitFrameRequest(replay.params, replay.time, 0, 0, 0,
        replay.fieldWidth, replay.fieldHeight, replay.camera, restored, diagnostic));
    assert(replay.steps == 80 && replay.windowWidth == 1280 && replay.windowHeight == 720);
    assert(restored.cameraPosition == captured.cameraPosition);
    assert(restored.cameraTarget == captured.cameraTarget && restored.cameraUp == captured.cameraUp);
    assert(restored.frame.time == captured.frame.time && restored.fovYRadians == captured.fovYRadians);
    assert(restored.params.preAffine == captured.params.preAffine);
    assert(restored.params.dynamicsSeed[0] == captured.params.dynamicsSeed[0]);
    assert(restored.params.dynamicsSeed[1] == captured.params.dynamicsSeed[1]);
    assert(restored.params.dynamicsSeed[2] == captured.params.dynamicsSeed[2]);
    assert(restored.params.pulseMaterial == captured.params.pulseMaterial);
    assert(restored.params.outputScale[0] == captured.params.outputScale[0]);
    assert(restored.params.feedbackIterations == captured.params.feedbackIterations);
    const auto reject = [&](const auto& bad) {
        save(bad); bool rejected = false;
        try { (void)loadDielectricReplay(path); } catch (const std::exception&) { rejected = true; }
        assert(rejected);
    };
    for (const auto& key : {"schema", "kernel", "camera_eye", "gain"}) {
        auto bad=json; bad.erase(key); reject(bad);
    }
    auto bad=json; bad["ray_steps"]=1.5; reject(bad);
    bad=json; bad["ray_steps"]=-1; reject(bad);
    bad=json; bad["gain"]="1"; reject(bad);
    bad=json; bad["gain"]=1e100; reject(bad);
    bad=json; bad["gpu_abi_version"]=0; reject(bad);
    bad=json; bad["field_extent"]={8192,8192}; reject(bad);
    bad=json; bad["field_extent"]={0,360}; reject(bad);
    bad=json; bad["eye_separation"]=.065; reject(bad);
    bad=json; bad["camera_target"]=bad["camera_eye"]; reject(bad);
    bad=json; bad["max_distance"]=99; reject(bad);
    bad=json; bad["schema"]="epic.dielectric.capture.v2"; reject(bad);
    // Old sidecars need no new capability marker.
    bad=json; bad.erase("optical_replay"); save(bad); (void)loadDielectricReplay(path);
    { std::ofstream out(path); out << "{\"gain\":1," << json.dump().substr(1); }
    bool duplicateRejected=false;
    try { (void)loadDielectricReplay(path); } catch (const std::exception&) { duplicateRejected=true; }
    assert(duplicateRejected);
    { std::ofstream out(path); out << std::string(65537,' '); }
    bool rejected=false;
    try { (void)loadDielectricReplay(path); } catch (const std::exception&) { rejected=true; }
    assert(rejected);
    std::filesystem::remove(path);
    std::cout << "Dielectric capture/replay contract passed\n";
}
