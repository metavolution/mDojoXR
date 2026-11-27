// Source-level integration contract for the optional refraction path. It
// protects the ordering and graph declarations that turn a real HDR capture
// into a safe sampled input for translucent mesh playback.

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "mgfx/FramePassAdmissionPolicy.h"

namespace {

std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

}  // namespace

int main() {
    const std::string engine = read("mGFX/src/Engine.cpp");
    const std::string scene = read("mGFX/src/ScenePass.cpp");
    const std::string orchestrator = read("mGFX/src/FrameOrchestrator.cpp");
    bool ok = require(!engine.empty() && !scene.empty() && !orchestrator.empty(),
                      "refraction source files must be readable from repo root");

    const mgfx::FramePassAdmission missingCapture = mgfx::resolveFramePassAdmission({
        .hasTranslucentDraws = true,
        .translucentPipelinesAvailable = true,
        .opaqueSceneCaptureOwned = true,
        .refractionRuntimeResourcesAvailable = false,
    });
    const mgfx::FramePassAdmission ready = mgfx::resolveFramePassAdmission({
        .hasTranslucentDraws = true,
        .translucentPipelinesAvailable = true,
        .opaqueSceneCaptureOwned = true,
        .refractionRuntimeResourcesAvailable = true,
    });
    ok &= require(missingCapture.translucentEnabled && !missingCapture.refractionEnabled &&
                      ready.refractionEnabled &&
                      engine.find("resolveFramePassAdmission") != std::string::npos,
                  "refraction must require effective translucency and live capture resources");
    ok &= require(orchestrator.find("if (plan.refractionEnabled && postPipeline)")
                      != std::string::npos,
                  "opaque capture image must be registered only for effective refraction");
    ok &= require(scene.find("graph.addPass(view.names->nameOpaqueSceneCopy)") != std::string::npos &&
                  scene.find("vkCmdCopyImage(cmd, sourceImage") != std::string::npos,
                  "opaque HDR pixels must be copied before refraction samples them");
    ok &= require(scene.find(".read(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL")
                      != std::string::npos &&
                  scene.find(".write(view.names->nameOpaqueCopy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL")
                      != std::string::npos,
                  "opaque capture copy must declare transfer resource ownership");
    ok &= require(scene.find("translucentPass.read(view.names->nameOpaqueCopy,")
                      != std::string::npos &&
                  scene.find("VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,")
                      != std::string::npos &&
                  scene.find("VK_ACCESS_2_SHADER_SAMPLED_READ_BIT") != std::string::npos,
                  "translucent refraction must declare the capture as a fragment-sampled read");

    const std::size_t copy = scene.find("nameOpaqueSceneCopy");
    const std::size_t translucent = scene.find("if (plan.translucentEnabled)");
    ok &= require(copy != std::string::npos && translucent != std::string::npos && copy < translucent,
                  "opaque capture must occur before translucent sampling");

    if (!ok) return 1;
    std::cout << "refraction capture contract: OK\n";
    return 0;
}
