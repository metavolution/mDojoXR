// Headless/source contract for skinning admission safety. The real validation
// code depends on GLM, which may be fetched by CMake in a full toolchain; this
// lightweight contract still fences the GPU-addressing invariants in minimal CI.

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

namespace {
std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
bool require(bool condition, std::string_view message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}
}  // namespace

int main() {
    bool ok = true;
    const std::string validation = read("mGFX/src/scene/AssetValidation.cpp");
    const std::string adoption = read("mGFX/src/Engine_Scene.cpp");
    const std::string sceneHandle = read("mGFX/include/mgfx/scene/SceneHandle.h");
    const std::string instanceBuilder = read("mGFX/include/mgfx/scene/DynamicInstance.h");

    ok &= require(!validation.empty() && !adoption.empty() && !sceneHandle.empty() &&
                      !instanceBuilder.empty(),
                  "skinning validation sources must be readable from repo root");
    ok &= require(validation.find("skinned object declares an empty joint palette") != std::string::npos &&
                      validation.find("joint palette range exceeds Scene::jointMatrices") != std::string::npos,
                  "scene admission must reject empty/out-of-range skin palettes");
    ok &= require(validation.find("joint index exceeds the object's palette size") != std::string::npos,
                  "scene admission must reject weighted vertex indices outside the local palette");
    ok &= require(validation.find("validateJointMatrices(scene, r)") != std::string::npos &&
                      validation.find("contains non-finite element (NaN/Inf)") != std::string::npos,
                  "scene admission must reject non-finite transform/joint data");
    ok &= require(instanceBuilder.find("std::bit_cast<float>(object.jointOffset)") != std::string::npos &&
                      adoption.find("scene::makeDynamicInstance(o, i)") != std::string::npos,
                  "asset instances must share the SceneObject palette unless explicit per-instance palettes exist");
    ok &= require(adoption.find("scene::needsSingleDynamicInstance(o)") != std::string::npos &&
                      adoption.find("scene::makeDynamicInstance(o)") != std::string::npos,
                  "single skinned adoption must use the group-relative instance builder");

    ok &= require(sceneHandle.find("jointOffset(other.jointOffset)") != std::string::npos &&
                      sceneHandle.find("numJoints(other.numJoints)") != std::string::npos &&
                      sceneHandle.find("jointOffset = other.jointOffset") != std::string::npos &&
                      sceneHandle.find("numJoints = other.numJoints") != std::string::npos,
                  "SceneHandle move operations must preserve skinning palette identity");

    if (!ok) return 1;
    std::cout << "asset skinning validation contract: OK\n";
    return 0;
}
