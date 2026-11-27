#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "assets/DojoAssetPreparation.h"

namespace {
struct FixtureDirectory {
    std::filesystem::path path;
    ~FixtureDirectory() {
        std::error_code ignored;
        if (!path.empty()) std::filesystem::remove_all(path, ignored);
    }
};

bool require(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}
}

int main() {
    namespace fs = std::filesystem;
    constexpr auto asset = "assets/gltf/obi_wans_light_saber.glb";
    std::ifstream input(asset, std::ios::binary);
    if (!require(input.good(), "bundled saber asset must exist")) return 1;
    std::vector<char> bytes((std::istreambuf_iterator<char>(input)), {});
    const std::string material = "BrilhoAzul";
    const auto found = std::search(bytes.begin(), bytes.end(), material.begin(), material.end());
    if (!require(found != bytes.end(), "fixture must contain the reviewed blade material")) return 1;
    *found = 'X'; // Equal-length edit preserves the GLB chunk layout.

    fs::create_directories("build");
    std::string pattern = "build/saber-preparation-contract-XXXXXX";
    char* created = mkdtemp(pattern.data());
    if (!require(created != nullptr, "could not create isolated fixture directory")) return 1;
    FixtureDirectory fixture{created};
    const fs::path altered = fixture.path / asset;
    fs::create_directories(altered.parent_path());
    std::ofstream output(altered, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!require(output.good(), "could not write isolated GLB fixture")) return 1;

    mdojo::DojoAssetPreparation preparation;
    const auto good = preparation.prepare(asset);
    bool ok = require(good.saberPresentation.status == mdojo::DojoSaberPresentationPrepStatus::Applied &&
                          good.scene != nullptr,
                      "bundled handle must reach the sealed CPU handoff");
    const auto rejected = preparation.prepare(altered.string());
    ok &= require(rejected.readiness == mdojo::AssetReadiness::Renderable &&
                      rejected.saberPresentation.status == mdojo::DojoSaberPresentationPrepStatus::Rejected &&
                      rejected.scene == nullptr,
                  "changed built-in topology must retain source evidence without an adoptable scene");
    if (!ok) return 1;
    std::puts("saber asset preparation contract ok");
}
